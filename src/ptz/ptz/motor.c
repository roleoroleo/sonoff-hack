/*
 * Copyright (c) 2020 roleo.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 3.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */

/*
 * Motor backend for the ptz_drv.ko driver (/dev/ptz)
 *
 * Driver constraints:
 * - every open() of /dev/ptz aborts the movement in progress and resets the
 *   speed, even if the device is only read. So while the motors are running
 *   the position is computed from the state file instead.
 * - the move ioctls don't check the mechanical limits, and steps done against
 *   the end stop are counted: the position would be wrong until the next boot.
 * - write() (absolute positioning) runs X and then Y, and a pending Y survives
 *   open() and stop: it can start at the end of a later, unrelated move.
 * - both axes run together only if started on the same file descriptor.
 * - the first movement after insmod is the homing: if it's aborted the origin
 *   is wrong.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "motor.h"
#include "ptz.h"

#define DEVICE                "/dev/ptz"
#define DRIVER_STATUS         "/proc/fortune"
#define STATE_FILE            "/tmp/ptz.state"

#define IOCTL_STOP            4
#define IOCTL_RIGHT           5
#define IOCTL_LEFT            6
#define IOCTL_DOWN            7
#define IOCTL_UP              8
#define IOCTL_SET_SPEED       9

#define STEPS_PER_UNIT        8
/* The driver reports a movement only after its first steps */
#define STATUS_DELAY_MS       150

#define HOMING_TIMEOUT_MS     25000
/* If one axis is slower than the other by this ratio, it's joystick noise */
#define MINOR_AXIS_RATIO      3

/* Requests are timed by the start of the process that serves them, so that the
 * length of a move doesn't depend on how long the commands take to run.
 * UniFi Protect sends a tap as a move and a stop a few ms apart. */
#define MS_PER_TICK           10
#define MIN_MOVE_MS           400
/* Requests closer than this can be served in the wrong order */
#define RACE_TICKS            15
/* The same, for what is sent when a diagonal is released */
#define RELEASE_TICKS         30
/* Time given to the tilt command that may follow a pan of the same request */
#define TILT_WAIT_MS          500

struct motor_state {
    long start;               // ms since boot
    int x, y;                 // position at start
    int dx, dy;               // signed steps to do
    int period;               // ms per step
    long request_start;       // last request accepted, ticks since boot
    long move_pid;            // last continuous move: 0 if not running
    long move_start;          // ticks: first request of the move
    long run_start;           // ms since boot: when the motors have started it
    long run_end;             // ms since boot: set when its stop is received
    long move_request;        // ticks: last request of the move
    int dir_x, dir_y;         // direction of the continuous move
    long stop_start;          // ticks
    int stop_dir_x, stop_dir_y;
    int stop_idle;            // the last stop has found nothing to stop
    long narrowed_start;      // ticks: request that removed an axis
    int from_idle;            // the last move has started with the motors stopped
};

static long request_pid = 0;
static long request_start = 0;

static long now_ms(void)
{
    double up = 0;
    FILE *f = fopen("/proc/uptime", "r");

    if (f != NULL) {
        if (fscanf(f, "%lf", &up) != 1) up = 0;
        fclose(f);
    }
    return (long) (up * 1000);
}

static int driver_busy(void)
{
    int status = 0;
    FILE *f = fopen(DRIVER_STATUS, "r");

    if (f != NULL) {
        if (fscanf(f, "status=%d", &status) != 1) status = 0;
        fclose(f);
    }
    return status != 0;
}

static int is_moving(struct motor_state *st)
{
    return driver_busy() ||
            (((st->dx != 0) || (st->dy != 0)) && (now_ms() - st->start < STATUS_DELAY_MS));
}

/* Returns a locked file descriptor. known is 0 if no command has been run
 * since the driver was loaded. */
static int state_lock(struct motor_state *st, int *known)
{
    int fd = open(STATE_FILE, O_RDWR | O_CREAT, 0600);

    if (fd < 0) return -1;
    while (flock(fd, LOCK_EX) != 0) {
        if (errno != EINTR) {
            close(fd);
            return -1;
        }
    }
    *known = (read(fd, st, sizeof(*st)) == sizeof(*st));
    if (!*known) memset(st, 0, sizeof(*st));

    return fd;
}

static void state_write(int fd, struct motor_state *st)
{
    if (lseek(fd, 0, SEEK_SET) != 0 || write(fd, st, sizeof(*st)) != sizeof(*st))
        fprintf(stderr, "Error writing %s\n", STATE_FILE);
}

static void state_save(int fd, struct motor_state *st)
{
    if (request_start > st->request_start) st->request_start = request_start;
    state_write(fd, st);
}

static int request_is_stale(struct motor_state *st)
{
    return (request_pid != 0) && (request_start < st->request_start);
}

static int clamp(int v, int min, int max)
{
    if (v < min) return min;
    if (v > max) return max;
    return v;
}

static int travelled(int steps, long done)
{
    if (steps < 0) return (done < -steps) ? -done : steps;
    return (done < steps) ? done : steps;
}

static int device_read(int fd, int *x, int *y)
{
    int buffer[10];

    memset(buffer, 0, sizeof(buffer));
    if (read(fd, buffer, sizeof(buffer)) < 0) {
        fprintf(stderr, "Error reading %s: %s\n", DEVICE, strerror(errno));
        return -1;
    }
    *x = buffer[3];
    *y = buffer[4];

    return 0;
}

static int device_open(void)
{
    int fd = open(DEVICE, O_RDWR);

    if (fd < 0) fprintf(stderr, "Error opening %s: %s\n", DEVICE, strerror(errno));
    return fd;
}

static int device_run(int fd, int ioctl_plus, int ioctl_minus, int units)
{
    unsigned int value = abs(units);

    if (units == 0) return 0;
    return ioctl(fd, (units > 0) ? ioctl_plus : ioctl_minus, &value);
}

/* Start a movement on a just opened device. dx and dy are signed steps,
 * multiple of STEPS_PER_UNIT. */
static int device_start(int fd, struct motor_state *st, int dx, int dy, int speed)
{
    unsigned int value = speed;

    if ((speed > 0) && (ioctl(fd, IOCTL_SET_SPEED, &value) < 0)) return -1;

    st->start = now_ms();
    st->dx = dx;
    st->dy = dy;
    // The driver waits (speed + 1) ms between steps, and its default speed is 1
    st->period = (speed > 0) ? speed + 1 : 2;

    if (device_run(fd, IOCTL_LEFT, IOCTL_RIGHT, dx / STEPS_PER_UNIT) < 0) return -1;
    if (device_run(fd, IOCTL_UP, IOCTL_DOWN, dy / STEPS_PER_UNIT) < 0) return -1;

    return 0;
}

/* Steps to do from pos in direction dir, without crossing the limits */
static int bounded_steps(int dir, int pos, int min, int max, int steps)
{
    int room = 0;

    if (dir > 0) room = max - pos;
    if (dir < 0) room = pos - min;
    if (room < 0) room = 0;
    if (steps > room) steps = room;

    return dir * (steps - steps % STEPS_PER_UNIT);
}

static int round_steps(int d)
{
    int half = STEPS_PER_UNIT / 2;

    return (d >= 0 ? d + half : d - half) / STEPS_PER_UNIT * STEPS_PER_UNIT;
}

void motor_use_parent_request(void)
{
    char path[64], line[512], *p;
    unsigned long long start;
    FILE *f;

    snprintf(path, sizeof(path), "/proc/%d/stat", (int) getppid());
    f = fopen(path, "r");
    if (f == NULL) return;
    if (fgets(line, sizeof(line), f) != NULL) {
        // The process name can contain spaces: skip it
        p = strrchr(line, ')');
        if ((p != NULL) && (sscanf(p + 1, " %*c %*s %*s %*s %*s %*s %*s %*s %*s %*s"
                " %*s %*s %*s %*s %*s %*s %*s %*s %*s %llu", &start) == 1)) {
            request_pid = getppid();
            request_start = (long) start;
        }
    }
    fclose(f);
}

int motor_get_position(struct motor_position *pos)
{
    struct motor_state st;
    int known, dev, ret = MOTOR_ERR;
    long elapsed;
    int fd = state_lock(&st, &known);

    if (fd < 0) return MOTOR_ERR;

    elapsed = now_ms() - st.start;
    pos->moving = is_moving(&st);
    if (pos->moving && !known) {
        pos->x = MAX_X / 2;
        pos->y = MAX_Y / 2;
        ret = 0;
    } else if (pos->moving) {
        pos->x = st.x;
        pos->y = st.y;
        if (st.period > 0) {
            pos->x += travelled(st.dx, elapsed / st.period);
            pos->y += travelled(st.dy, elapsed / st.period);
        }
        ret = 0;
    } else {
        dev = device_open();
        if (dev >= 0) {
            ret = (device_read(dev, &pos->x, &pos->y) == 0) ? 0 : MOTOR_ERR;
            close(dev);
        }
    }
    close(fd);

    return ret;
}

/* A move along one of the two directions of a diagonal */
static int is_narrower(int dir_x, int dir_y, int old_x, int old_y)
{
    return (old_x != 0) && (old_y != 0) &&
            (((dir_x == old_x) && (dir_y == 0)) || ((dir_x == 0) && (dir_y == old_y)));
}

/* (Re)start the continuous move described by the state */
static int run_move(struct motor_state *st, int speed, int time_x, int time_y)
{
    int period = (speed > 0) ? speed + 1 : 2;
    int ret = MOTOR_ERR;
    int dev = device_open();

    if (dev < 0) return MOTOR_ERR;
    if (device_read(dev, &st->x, &st->y) == 0) {
        ret = device_start(dev, st,
                bounded_steps(st->dir_x, st->x, MIN_X, MAX_X, time_x / period),
                bounded_steps(st->dir_y, st->y, MIN_Y, MAX_Y, time_y / period), speed);
        if (ret != 0) {
            fprintf(stderr, "Error moving: %s\n", strerror(errno));
            ret = MOTOR_ERR;
        }
    }
    close(dev);

    return ret;
}

/* A pan has been received while moving diagonally: if its request doesn't have
 * a tilt too, remove the tilt. It can be known only after this process ends. */
static void drop_tilt_later(int lock_fd, int speed)
{
    struct motor_state st;
    int known, fd, i;

    if (fork() != 0) return;
    // The lock is shared with the parent until all the copies are closed
    close(lock_fd);
    setsid();
    for (i = 0; i < 3; i++) close(i);
    usleep(TILT_WAIT_MS * 1000);

    fd = state_lock(&st, &known);
    if (fd >= 0) {
        if ((st.move_pid == request_pid) && (st.move_request == request_start) &&
                (st.request_start == request_start) && (st.dir_y != 0)) {
            st.dir_y = 0;
            st.narrowed_start = request_start;
            run_move(&st, speed, MOTOR_MOVE_TIMEOUT_MS, MOTOR_MOVE_TIMEOUT_MS);
            state_save(fd, &st);
        }
        close(fd);
    }
    _exit(0);
}

int motor_move(int dir_x, int dir_y, int speed, int time_ms)
{
    struct motor_state st;
    int known, period, moving, same_request, time_x, late = 0;
    long length;
    int ret = 0;
    int fd = state_lock(&st, &known);

    if (fd < 0) return MOTOR_ERR;

    moving = is_moving(&st);
    if (!known && moving) {
        close(fd);
        return MOTOR_HOMING;
    }

    if (time_ms < 0) time_ms = MOTOR_MOVE_TIMEOUT_MS;
    period = (speed > 0) ? speed + 1 : 2;
    moving = moving && (st.move_pid != 0) && (st.run_end == 0);
    same_request = (request_pid != 0) && (request_pid == st.move_pid) &&
            (request_start == st.move_request);

    if (request_pid != 0) {
        length = st.stop_start - request_start;
        // Its stop has already been served, or it has even started before
        late = (same_request && (st.run_end != 0)) ||
                ((st.stop_start != 0) && (st.stop_start == st.request_start) &&
                ((!same_request && (length >= 0) && (st.move_request < request_start)) ||
                 (!same_request && (length < 0) && (length >= -RACE_TICKS) && st.stop_idle)));
        if (late) {
            time_ms = length * MS_PER_TICK;
            if (time_ms < MIN_MOVE_MS) time_ms = MIN_MOVE_MS;
        } else if (request_start < st.request_start) {
            goto out;
        } else if ((st.stop_start != 0) && (request_start - st.stop_start <= RELEASE_TICKS) &&
                is_narrower(dir_x, dir_y, st.stop_dir_x, st.stop_dir_y)) {
            // Protect can send this when a diagonal is released, and no stop follows
            goto out;
        }
    }

    time_x = time_ms;
    if (same_request) {
        if (dir_y == st.dir_y && dir_y != 0) {
            // The tilt was already running: see drop_tilt_later()
            st.move_pid = -request_pid;
            state_save(fd, &st);
            goto out;
        }
        if (period > st.period * MINOR_AXIS_RATIO) goto out;
        if (st.period <= period * MINOR_AXIS_RATIO) {
            if (dir_x == 0) dir_x = st.dir_x;
            if (dir_y == 0) dir_y = st.dir_y;
            if (st.period < period) speed = st.period - 1;
        }
        if (late) {
            // The pan has been served before the stop
            time_x = st.run_end - now_ms();
            if (time_x < 0) time_x = 0;
        }
        if (st.move_start == request_start) st.run_start = now_ms();
        st.move_pid = -request_pid;
    } else if (request_pid != 0 && !late && moving) {
        int same_pan = (dir_x != 0) && (dir_x == st.dir_x) && (period == st.period);
        int same_tilt = (dir_x == 0) && (st.dir_x == 0) && (dir_y == st.dir_y) && (period == st.period);

        if (is_narrower(dir_x, dir_y, st.dir_x, st.dir_y)) st.narrowed_start = request_start;
        // A client can repeat the request while the user holds the button: don't
        // restart the motors every time
        if ((same_pan || same_tilt) && (now_ms() - st.start < MOTOR_MOVE_TIMEOUT_MS / 2)) {
            st.move_pid = request_pid;
            st.move_request = request_start;
            if (st.dir_y != 0 && same_pan) {
                st.narrowed_start = 0;
                drop_tilt_later(fd, speed);
            }
            state_save(fd, &st);
            goto out;
        }
    }

    if (!same_request) {
        if (!moving || (dir_x != st.dir_x) || (dir_y != st.dir_y)) {
            st.move_start = request_start;
            st.run_start = now_ms();
            st.from_idle = !moving;
        }
        st.move_pid = (request_pid != 0) ? request_pid : -1;
        st.move_request = request_start;
    }
    st.dir_x = dir_x;
    st.dir_y = dir_y;
    st.run_end = late ? now_ms() + time_ms : 0;
    ret = run_move(&st, speed, time_x, time_ms);
    if (late) {
        st.stop_idle = 0;
        state_write(fd, &st);
    } else {
        state_save(fd, &st);
    }

out:
    close(fd);
    return ret;
}

int motor_goto(int x, int y, int speed)
{
    struct motor_state st;
    int known, dev, waited = 0;
    int ret = MOTOR_ERR;
    int fd;

    while (1) {
        fd = state_lock(&st, &known);
        if (fd < 0) return MOTOR_ERR;
        if (known || !driver_busy() || (waited >= HOMING_TIMEOUT_MS)) break;
        close(fd);
        usleep(200 * 1000);
        waited += 200;
    }
    if (request_is_stale(&st)) {
        close(fd);
        return 0;
    }

    st.move_pid = 0;
    dev = device_open();
    if (dev >= 0) {
        if (device_read(dev, &st.x, &st.y) == 0) {
            ret = device_start(dev, &st,
                    round_steps(clamp(x, MIN_X, MAX_X) - st.x),
                    round_steps(clamp(y, MIN_Y, MAX_Y) - st.y), speed);
            if (ret != 0) {
                fprintf(stderr, "Error moving: %s\n", strerror(errno));
                ret = MOTOR_ERR;
            }
        }
        close(dev);
    }
    state_save(fd, &st);
    close(fd);

    return ret;
}

int motor_stop(void)
{
    struct motor_state st;
    unsigned int value = 0;
    int known, dev, moving;
    long wanted, done;
    int ret = 0;
    int fd = state_lock(&st, &known);

    if (fd < 0) return MOTOR_ERR;

    moving = is_moving(&st);
    if (!known && moving) {
        close(fd);
        return MOTOR_HOMING;
    }
    if (request_is_stale(&st)) {
        // A stop older than the move is valid only if there was nothing else to
        // stop, or if the move is what remains of a released diagonal
        long age = st.request_start - request_start;
        int own = (st.request_start == st.move_request) &&
                ((st.from_idle && (age <= RACE_TICKS)) ||
                 ((st.narrowed_start == st.move_request) && (age <= RELEASE_TICKS)));

        if (!own) {
            close(fd);
            return 0;
        }
    }

    if ((request_pid != 0) && moving && (st.move_pid != 0) &&
            (st.run_end != 0) && (now_ms() < st.run_end)) {
        // Already ending: this stop can belong to a move not served yet
        st.stop_start = request_start;
        st.stop_idle = 1;
        st.stop_dir_x = 0;
        st.stop_dir_y = 0;
        state_save(fd, &st);
        close(fd);
        return 0;
    }

    if (request_pid != 0) {
        st.stop_start = request_start;
        st.stop_idle = !moving;
        st.stop_dir_x = (st.move_pid != 0) ? st.dir_x : 0;
        st.stop_dir_y = (st.move_pid != 0) ? st.dir_y : 0;

        if (moving && (st.move_pid != 0) && (st.move_start != 0)) {
            wanted = (request_start - st.move_start) * MS_PER_TICK;
            if (wanted < MIN_MOVE_MS) wanted = MIN_MOVE_MS;
            done = now_ms() - st.run_start;
            if (wanted - done >= st.period * STEPS_PER_UNIT) {
                st.run_end = now_ms() + wanted - done;
                ret = run_move(&st, st.period - 1, wanted - done, wanted - done);
                state_save(fd, &st);
                close(fd);
                return ret;
            }
        }
    }

    if (moving) {
        ret = MOTOR_ERR;
        dev = device_open();
        if (dev >= 0) {
            // Power off the coils. The driver reports idle only after another open.
            ret = (ioctl(dev, IOCTL_STOP, &value) < 0) ? MOTOR_ERR : 0;
            close(dev);
            dev = device_open();
            if (dev >= 0) {
                if (device_read(dev, &st.x, &st.y) != 0) ret = MOTOR_ERR;
                close(dev);
            }
        }
    }
    st.dx = 0;
    st.dy = 0;
    st.run_end = now_ms();
    if (request_pid == 0) st.move_pid = 0;
    state_save(fd, &st);
    close(fd);

    return ret;
}

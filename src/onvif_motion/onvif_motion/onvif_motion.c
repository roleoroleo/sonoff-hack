/*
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
 * Turns the motion notifications of the stock firmware into the alarm file
 * read by onvif_notify_server.
 *
 * The stock AlarmServer touches a notice file each time it detects motion.
 * The alarm file is created on the first touch and removed once no touch
 * has been seen for the hold time.
 */

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <libgen.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/signalfd.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_NOTICE_FILE "/tmp/colinkPushNotice"
#define DEFAULT_ALARM_FILE "/tmp/onvif_notify_server/motion_alarm"
#define DEFAULT_HOLD_S 10

static int debug;

static void dbg(const char *fmt, ...)
{
    char ts[16];
    time_t now;
    va_list args;

    if (!debug)
        return;
    now = time(NULL);
    strftime(ts, sizeof(ts), "%H:%M:%S", localtime(&now));
    fprintf(stderr, "%s ", ts);
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
}

static uint64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void alarm_on(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT, 0644);

    if (fd == -1) {
        fprintf(stderr, "Cannot create %s: %s\n", path, strerror(errno));
        return;
    }
    close(fd);
    dbg("motion start\n");
}

static void alarm_off(const char *path)
{
    if (unlink(path) == -1 && errno != ENOENT)
        fprintf(stderr, "Cannot remove %s: %s\n", path, strerror(errno));
    dbg("motion stop\n");
}

/* Returns 1 if the batch read from fd contains an event on name. */
static int read_events(int fd, const char *name)
{
    char buf[4096] __attribute__ ((aligned(__alignof__(struct inotify_event))));
    const struct inotify_event *ev;
    ssize_t len;
    char *p;
    int hit = 0;

    for (;;) {
        len = read(fd, buf, sizeof(buf));
        if (len <= 0)
            break;
        for (p = buf; p < buf + len; p += sizeof(*ev) + ev->len) {
            ev = (const struct inotify_event *) p;
            if (ev->mask & IN_Q_OVERFLOW)
                hit = 1;
            else if (ev->len && !(ev->mask & IN_ISDIR) && strcmp(ev->name, name) == 0)
                hit = 1;
        }
    }

    return hit;
}

static void usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [-i notice_file] [-o alarm_file] [-t hold_seconds] [-d]\n"
            "  -i  file touched by the firmware on motion (default %s)\n"
            "  -o  file present while motion is active (default %s)\n"
            "  -t  seconds without motion before the alarm ends (default %d)\n"
            "  -d  print debug messages\n",
            prog, DEFAULT_NOTICE_FILE, DEFAULT_ALARM_FILE, DEFAULT_HOLD_S);
}

int main(int argc, char **argv)
{
    const char *notice = DEFAULT_NOTICE_FILE;
    const char *alarm_file = DEFAULT_ALARM_FILE;
    int hold_s = DEFAULT_HOLD_S;
    char dir_buf[PATH_MAX], name_buf[PATH_MAX];
    char *dir, *name;
    sigset_t sigs;
    struct pollfd pfd[2];
    uint64_t until = 0;
    int active = 0;
    int fd, sfd, opt, timeout, stop = 0;

    while ((opt = getopt(argc, argv, "i:o:t:dh")) != -1) {
        switch (opt) {
        case 'i': notice = optarg; break;
        case 'o': alarm_file = optarg; break;
        case 't': hold_s = atoi(optarg); break;
        case 'd': debug = 1; break;
        default: usage(argv[0]); return 1;
        }
    }
    if (hold_s <= 0) {
        usage(argv[0]);
        return 1;
    }

    /* dirname() and basename() may modify their argument. */
    snprintf(dir_buf, sizeof(dir_buf), "%s", notice);
    snprintf(name_buf, sizeof(name_buf), "%s", notice);
    dir = dirname(dir_buf);
    name = basename(name_buf);

    sigemptyset(&sigs);
    sigaddset(&sigs, SIGTERM);
    sigaddset(&sigs, SIGINT);
    sigaddset(&sigs, SIGHUP);
    sigprocmask(SIG_BLOCK, &sigs, NULL);
    sfd = signalfd(-1, &sigs, SFD_CLOEXEC);
    if (sfd == -1) {
        fprintf(stderr, "signalfd: %s\n", strerror(errno));
        return 1;
    }

    fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd == -1) {
        fprintf(stderr, "inotify_init1: %s\n", strerror(errno));
        return 1;
    }
    if (inotify_add_watch(fd, dir, IN_CREATE | IN_MODIFY | IN_ATTRIB) == -1) {
        fprintf(stderr, "Cannot watch %s: %s\n", dir, strerror(errno));
        return 1;
    }

    alarm_off(alarm_file);
    dbg("watching %s/%s\n", dir, name);

    pfd[0].fd = fd;
    pfd[0].events = POLLIN;
    pfd[1].fd = sfd;
    pfd[1].events = POLLIN;

    while (!stop) {
        timeout = -1;
        if (active) {
            uint64_t now = now_ms();
            if (now >= until) {
                alarm_off(alarm_file);
                active = 0;
            } else {
                timeout = (int) (until - now);
            }
        }

        if (poll(pfd, 2, timeout) == -1) {
            if (errno == EINTR)
                continue;
            fprintf(stderr, "poll: %s\n", strerror(errno));
            break;
        }

        if (pfd[1].revents & POLLIN) {
            stop = 1;
        } else if ((pfd[0].revents & POLLIN) && read_events(fd, name)) {
            until = now_ms() + (uint64_t) hold_s * 1000;
            if (!active) {
                alarm_on(alarm_file);
                active = 1;
            }
        }
    }

    if (active)
        alarm_off(alarm_file);
    close(fd);
    close(sfd);

    return 0;
}

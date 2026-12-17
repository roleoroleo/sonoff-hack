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
 * Motor backend for the cams whose vendor firmware provides libhardware.so
 */

#include <string.h>
#include <unistd.h>

#include "libptz.h"
#include "motor.h"
#include "ptz.h"

static int send_action(int action, int speed, int x, int y)
{
    int ptz_arg[8];

    memset(ptz_arg, 0, sizeof(ptz_arg));
    ptz_arg[0] = action;
    ptz_arg[2] = speed;
    ptz_arg[3] = x;
    ptz_arg[4] = y;

    return hw_ptz_sendptz(ptz_arg);
}

void motor_use_parent_request(void)
{
}

int motor_get_position(struct motor_position *pos)
{
    int buffer[10];

    memset(buffer, 0, sizeof(buffer));
    if (hw_ptz_pos_read(0, buffer, 0, 0) != 0) return MOTOR_ERR;
    pos->x = buffer[3];
    pos->y = buffer[4];
    pos->moving = 0;

    return 0;
}

int motor_move(int dir_x, int dir_y, int speed, int time_ms)
{
    int action;

    if (dir_x != 0)
        action = (dir_x > 0) ? ACTION_LEFT : ACTION_RIGHT;
    else
        action = (dir_y > 0) ? ACTION_UP : ACTION_DOWN;

    if (send_action(action, speed, -1, -1) != 0) return MOTOR_ERR;
    if (time_ms < 0) return 0;

    usleep(time_ms * 1000);
    return motor_stop();
}

int motor_goto(int x, int y, int speed)
{
    return send_action(ACTION_GO, speed, x, y);
}

int motor_stop(void)
{
    return send_action(ACTION_STOP, 0, -1, -1);
}

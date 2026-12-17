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

#ifndef MOTOR_H
#define MOTOR_H

#define MOTOR_ERR             -1
#define MOTOR_HOMING          -2

/* A move that is never stopped ends after this time */
#define MOTOR_MOVE_TIMEOUT_MS  10000

struct motor_position {
    int x;
    int y;
    int moving;
};

/* Tell the backend that this command belongs to the request served by the
 * parent process: commands of one request are merged (pan + tilt = diagonal)
 * and the start times of the requests give the order and the length of moves. */
void motor_use_parent_request(void);

int motor_get_position(struct motor_position *pos);
/* Start moving. dir_x: 1 left, -1 right; dir_y: 1 up, -1 down. */
int motor_move(int dir_x, int dir_y, int speed, int time_ms);
int motor_goto(int x, int y, int speed);
int motor_stop(void);

#endif //MOTOR_H

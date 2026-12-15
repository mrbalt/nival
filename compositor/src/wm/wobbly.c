// SPDX-License-Identifier: GPL-2.0-or-later
// Based on KWin's Wobbly Windows effect.
// SPDX-FileCopyrightText: 2008 Cédric Borgese <cedric.borgese@gmail.com>
// The 4x4 control surface and default spring parameters follow KWin's effect.
// The middle of the title edge is held during a move.
#include <math.h>
#include <test.h>

#include "wobbly.h"

static double limit(double value, double low, double high) {
	return fmax(low, fmin(value, high));
}

static vec2 rest_point(ivec2 origin, ivec2 size, int i, int j) {
	return (vec2){.x = origin.x + (double)size.width * i / 3.0,
	              .y = origin.y + (double)size.height * j / 3.0};
}

void wobbly_start(struct wobbly_window *state, ivec2 old_origin, ivec2 old_size,
                  struct wobbly_parameters parameters) {
	state->active = true;
	state->parameters = parameters;
	state->anchor = 1;
	for (int j = 0; j < WOBBLY_GRID_SIZE; j++) {
		for (int i = 0; i < WOBBLY_GRID_SIZE; i++) {
			int index = j * WOBBLY_GRID_SIZE + i;
			state->position[index] = rest_point(old_origin, old_size, i, j);
			state->velocity[index] = (vec2){};
		}
	}
}

void wobbly_grab(struct wobbly_window *state, double x, double y) {
	int i = (int)lround(limit(x, 0, 1) * (WOBBLY_GRID_SIZE - 1));
	int j = (int)lround(limit(y, 0, 1) * (WOBBLY_GRID_SIZE - 1));
	state->anchor = j * WOBBLY_GRID_SIZE + i;
}

// One small time step. Every point is pulled towards its own place (less strongly
// the further it is from the grabbed point) and towards keeping its distance to its
// neighbours. The grabbed point goes wherever the window goes.
static bool wobbly_step(struct wobbly_window *state, ivec2 origin, ivec2 size,
                        double dt) {
	const double home_pull = 150, neighbour_pull = 85, damping = 8;
	const int n = WOBBLY_GRID_SIZE;
	int ai = state->anchor % n, aj = state->anchor / n;
	vec2 force[WOBBLY_POINT_COUNT];
	for (int j = 0; j < n; j++) {
		for (int i = 0; i < n; i++) {
			int index = j * n + i;
			vec2 pos = state->position[index], home = rest_point(origin, size, i, j);
			double away = hypot(i - ai, j - aj);
			double k = home_pull / (1 + 0.45 * away);
			vec2 f = {.x = (home.x - pos.x) * k, .y = (home.y - pos.y) * k};
			const int di[] = {-1, 1, 0, 0}, dj[] = {0, 0, -1, 1};
			for (int d = 0; d < 4; d++) {
				int ni = i + di[d], nj = j + dj[d];
				if (ni < 0 || ni >= n || nj < 0 || nj >= n) {
					continue;
				}
				vec2 other = state->position[nj * n + ni];
				vec2 other_home = rest_point(origin, size, ni, nj);
				f.x += ((other.x - other_home.x) - (pos.x - home.x)) * neighbour_pull;
				f.y += ((other.y - other_home.y) - (pos.y - home.y)) * neighbour_pull;
			}
			force[index] = f;
		}
	}
	bool moving = false;
	double keep = exp(-damping * dt);
	for (int index = 0; index < WOBBLY_POINT_COUNT; index++) {
		vec2 home = rest_point(origin, size, index % n, index / n);
		vec2 *v = &state->velocity[index], *p = &state->position[index];
		if (index == state->anchor) {
			*p = home;
			*v = (vec2){};
			continue;
		}
		v->x = v->x * keep + force[index].x * dt;
		v->y = v->y * keep + force[index].y * dt;
		p->x += v->x * dt;
		p->y += v->y * dt;
		p->x = limit(p->x, home.x - WOBBLY_MARGIN, home.x + WOBBLY_MARGIN);
		p->y = limit(p->y, home.y - WOBBLY_MARGIN, home.y + WOBBLY_MARGIN);
		if (fabs(v->x) > 12 || fabs(v->y) > 12 || fabs(p->x - home.x) > 0.7 ||
		    fabs(p->y - home.y) > 0.7) {
			moving = true;
		}
	}
	return moving;
}

bool wobbly_advance(struct wobbly_window *state, ivec2 origin, ivec2 size,
                    double elapsed_ms) {
	if (!state->active) {
		return false;
	}
	if (size.width <= 0 || size.height <= 0) {
		state->active = false;
		return false;
	}
	double remaining = limit(elapsed_ms, 1.0, 50.0) / 1000.0;
	bool moving = true;
	while (remaining > 0) {
		double step = fmin(remaining, 0.004);
		moving = wobbly_step(state, origin, size, step);
		remaining -= step;
	}
	if (!moving) {
		state->active = false;
	}
	return moving;
}

vec2 wobbly_point(const vec2 *points, double x, double y) {
	double u = 1.0 - x, v = 1.0 - y;
	double bx[4] = {u * u * u, 3.0 * x * u * u,
	                3.0 * x * x * u, x * x * x};
	double by[4] = {v * v * v, 3.0 * y * v * v,
	                3.0 * y * y * v, y * y * y};
	vec2 result = {};
	for (int j = 0; j < 4; j++) {
		for (int i = 0; i < 4; i++) {
			double weight = bx[i] * by[j];
			result.x += points[j * 4 + i].x * weight;
			result.y += points[j * 4 + i].y * weight;
		}
	}
	return result;
}

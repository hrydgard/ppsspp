// Smooth output for ScaleFX, part 1 of 2: finds the lines, at 3x
//
// The 3x image has every slope as a staircase with steps of one subpixel. This follows each edge between
// two subpixels to the steps at both ends of its run, for a straight line from the middle of one step to the
// middle of the other. Only steps ScaleFX made count, so what it left alone stays sharp.
//
// xy: the line at the start and end of the right edge of this subpixel. zw: the same for the bottom edge.
// Stored as 100 + 200 * the distance in subpixels, positive is into this subpixel.
// If the first value is 250, the line reaches the edge in the middle and then may go back. The second is then
// 3 * start + end, where 0 is half a subpixel away from this one, 1 is on the edge and 2 is half a subpixel into it.

#ifdef GL_ES
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
precision mediump int;
#endif

uniform sampler2D sampler0;
uniform vec2 u_texelDelta;
varying vec2 v_texcoord0;

vec4 P(vec2 offset) {
	return texture2D(sampler0, v_texcoord0 + offset * u_texelDelta);
}

float dist(vec4 a, vec4 b) {
	vec3 d = abs(a.rgb - b.rgb);
	return d.r + d.g + d.b;
}

// The 3x pass marks the subpixels it recolored with an alpha just below 1.
bool marked(vec4 c) {
	return c.a < 0.998;
}

// Follows the edge between C (this subpixel) and N (at side). Returns the number of steps to the end of the run,
// and where the line is there: 0.5 is half a subpixel into C's side, -0.5 into N's, 0 if it just ends.
vec2 findEnd(vec2 side, vec2 dir, vec4 C, vec4 N, float limit) {
	for (int i = 1; i <= 4; i++) {
		vec4 c = P(dir * float(i));
		vec4 n = P(side + dir * float(i));
		bool cIsC = dist(c, C) < limit;
		bool nIsN = dist(n, N) < limit;
		if (!(cIsC && nIsN)) {
			float h = 0.0;
			if (marked(c) || marked(n) || marked(C) || marked(N)) {
				if (nIsN && dist(c, N) < limit) {
					h = 0.5;
				} else if (cIsC && dist(n, C) < limit) {
					h = -0.5;
				}
			}
			return vec2(float(i), h);
		}
	}
	return vec2(5.0, 0.0);
}

vec2 findLine(vec2 side, vec2 along, vec4 C) {
	vec4 N = P(side);
	float limit = 0.5 * dist(C, N);
	if (limit < 0.01) {
		return vec2(100.0, 100.0);
	}
	vec2 a = findEnd(side, -along, C, N, limit);
	vec2 b = findEnd(side, along, C, N, limit);
	// Distances from the start and end of this subpixel to the ends of the run.
	vec2 da = vec2(a.x - 1.0, a.x);
	vec2 db = vec2(b.x, b.x - 1.0);
	float len = a.x + b.x - 1.0;

	vec2 h;
	if (a.y * b.y < 0.0) {
		// A step up and a step down: part of a slope.
		h = mix(vec2(a.y), vec2(b.y), da / len);
	} else if (len < 1.5) {
		return vec2(250.0, 6.0 * a.y + 2.0 * b.y + 4.0);
	} else {
		// A bump, or the end of a slope. Flattens out towards the middle.
		float reach = a.y * b.y > 0.0 ? 0.5 * len : min(0.5 * len, 1.5);
		h = a.y * max(1.0 - da / reach, 0.0) + b.y * max(1.0 - db / reach, 0.0);
	}
	return floor(h * 200.0 + 100.5);
}

void main() {
	vec4 C = P(vec2(0.0, 0.0));
	gl_FragColor = vec4(findLine(vec2(1.0, 0.0), vec2(0.0, 1.0), C), findLine(vec2(0.0, 1.0), vec2(1.0, 0.0), C)) / 255.0;
}

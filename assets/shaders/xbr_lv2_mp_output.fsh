/*
   Hyllian's xBR-lv2 Shader Accuracy (tweak by guest.r), multi-pass version
   Pass 3 of 3: blending, at the output resolution

   Copyright (C) 2011-2015 Hyllian - sergiogdb@gmail.com

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software and associated documentation files (the "Software"), to deal
   in the Software without restriction, including without limitation the rights
   to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
   copies of the Software, and to permit persons to whom the Software is
   furnished to do so, subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
   THE SOFTWARE.

   Incorporates some of the ideas from SABR shader. Thanks to Joshua Street.
*/

// sampler0: the edge flags from pass 2.
// sampler1: the colors from pass 1.

#ifdef GL_ES
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
precision mediump int;
#endif

uniform sampler2D sampler0;
uniform sampler2D sampler1;
uniform vec2 u_texelDelta;
uniform vec2 u_pixelDelta;
varying vec2 v_texcoord0;

const float XBR_SCALE = 3.0;

const vec4 Ao = vec4(1.0, -1.0, -1.0,  1.0);
const vec4 Bo = vec4(1.0,  1.0, -1.0, -1.0);
const vec4 Co = vec4(1.5,  0.5, -0.5,  0.5);
const vec4 Bx = vec4(0.5,  2.0, -0.5, -2.0);
const vec4 Cx = vec4(1.0,  1.0, -0.5,  0.0);
const vec4 By = vec4(2.0,  0.5, -2.0, -0.5);
const vec4 Cy = vec4(2.0,  0.0, -1.0,  0.5);
const vec4 Ci = vec4(0.25, 0.25, 0.25, 0.25);

const vec4 zero = vec4(0.0, 0.0, 0.0, 0.0);
const vec4 one  = vec4(1.0, 1.0, 1.0, 1.0);

vec4 flag(vec4 flags, float bit) {
	return mod(floor(flags / bit), 2.0);
}

float c_df(vec3 c1, vec3 c2) {
	vec3 df = abs(c1 - c2);
	return df.r + df.g + df.b;
}

void main() {
	vec2 pos = v_texcoord0 / u_texelDelta;
	vec2 fp = fract(pos);
	vec2 center = (floor(pos) + 0.5) * u_texelDelta;

	vec3 E = texture2D(sampler1, center).rgb;
	vec4 flags = floor(texture2D(sampler0, center) * 255.0 + 0.5);
	// Skip the scaling if the output is smaller than 1.6x the input, in area so rotating doesn't matter.
	vec2 scale = u_texelDelta / u_pixelDelta;
	if (flags.x + flags.y + flags.z + flags.w == 0.0 || scale.x * scale.y <= 2.56) {
		gl_FragColor = vec4(E, 1.0);
		return;
	}

	vec4 delta   = vec4(1.0 / XBR_SCALE);
	vec4 delta_l = vec4(0.5 / XBR_SCALE, 1.0 / XBR_SCALE, 0.5 / XBR_SCALE, 1.0 / XBR_SCALE);
	vec4 delta_u = delta_l.yxwz;

	// These inequations define the line below which interpolation occurs.
	vec4 fx   = Ao * fp.y + Bo * fp.x;
	vec4 fx_l = Ao * fp.y + Bx * fp.x;
	vec4 fx_u = Ao * fp.y + By * fp.x;

	vec4 fx45i = flag(flags, 1.0) * clamp((fx   + delta   - Co - Ci) / (2.0 * delta  ), zero, one);
	vec4 fx45  = flag(flags, 2.0) * clamp((fx   + delta   - Co     ) / (2.0 * delta  ), zero, one);
	vec4 fx30  = flag(flags, 4.0) * clamp((fx_l + delta_l - Cx     ) / (2.0 * delta_l), zero, one);
	vec4 fx60  = flag(flags, 8.0) * clamp((fx_u + delta_u - Cy     ) / (2.0 * delta_u), zero, one);
	vec4 maximos = max(max(fx30, fx60), max(fx45, fx45i));
	vec4 px = flag(flags, 16.0);

	vec2 dx = vec2(u_texelDelta.x, 0.0);
	vec2 dy = vec2(0.0, u_texelDelta.y);

	vec3 res1 = E;
	vec3 res2 = E;
	if (maximos.x > 0.0) {
		res1 = mix(res1, texture2D(sampler1, center + mix( dy,  dx, px.x)).rgb, maximos.x);
	}
	if (maximos.z > 0.0) {
		res1 = mix(res1, texture2D(sampler1, center + mix(-dy, -dx, px.z)).rgb, maximos.z);
	}
	if (maximos.y > 0.0) {
		res2 = mix(res2, texture2D(sampler1, center + mix( dx, -dy, px.y)).rgb, maximos.y);
	}
	if (maximos.w > 0.0) {
		res2 = mix(res2, texture2D(sampler1, center + mix(-dx,  dy, px.w)).rgb, maximos.w);
	}

	gl_FragColor = vec4(mix(res1, res2, step(c_df(E, res1), c_df(E, res2))), 1.0);
}

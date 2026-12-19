/*
   Hyllian's xBR-lv2 Shader Accuracy (tweak by guest.r), multi-pass version
   Pass 1 of 3: corner directions, at 1x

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

// rgb: the input color.
// a:   which way the edge runs through the corner shared by E, F, H and I, as state / 4:
//      0 = clearly H-F, 1 = H-F, 2 = undecided, 3 = E-I, 4 = clearly E-I.
// All four pixels around a corner need this comparison, so doing it per corner does it once.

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

const vec3 rgbw = vec3(14.352, 28.176, 5.472);

vec3 P(float x, float y) {
	return texture2D(sampler0, v_texcoord0 + vec2(x, y) * u_texelDelta).rgb;
}

float wd(vec3 a, vec3 b) {
	return dot(abs(a - b), rgbw);
}

void main() {
	//    B
	// D  E  F  F4
	// G  H  I  I4
	//    H5 I5
	vec3 B  = P( 0.0, -1.0);
	vec3 C  = P( 1.0, -1.0);
	vec3 D  = P(-1.0,  0.0);
	vec3 E  = P( 0.0,  0.0);
	vec3 F  = P( 1.0,  0.0);
	vec3 F4 = P( 2.0,  0.0);
	vec3 G  = P(-1.0,  1.0);
	vec3 H  = P( 0.0,  1.0);
	vec3 I  = P( 1.0,  1.0);
	vec3 I4 = P( 2.0,  1.0);
	vec3 H5 = P( 0.0,  2.0);
	vec3 I5 = P( 1.0,  2.0);

	float hf = wd(E, C) + wd(E, G) + wd(I, H5) + wd(I, F4) + 4.0 * wd(H, F);
	float ei = wd(H, D) + wd(H, I5) + wd(F, I4) + wd(F, B) + 4.0 * wd(E, I);

	float state = 2.0;
	if (hf < ei) {
		state = hf + 0.1 <= ei ? 0.0 : 1.0;
	} else if (ei < hf) {
		state = ei + 0.1 <= hf ? 4.0 : 3.0;
	}
	gl_FragColor = vec4(E, state / 4.0);
}

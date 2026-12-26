/*
   ScaleFX by Sp00kyFox, 2017-03-01, ported to PPSSPP
   Pass 1 of 5: color distances to four neighbors, at 1x

   ScaleFX is an edge interpolation algorithm specialized in pixel art. It
   interpolates edges up to level 6 and makes smooth transitions between
   different slopes, using only colors present in the original.

   Copyright (c) 2016 Sp00kyFox - ScaleFX@web.de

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
*/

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

vec3 P(float x, float y) {
	return texture2D(sampler0, v_texcoord0 + vec2(x, y) * u_texelDelta).rgb;
}

// Reference: http://www.compuphase.com/cmetric.htm
float dist(vec3 a, vec3 b) {
	float r = 0.5 * (a.r + b.r);
	vec3 d = a - b;
	vec3 c = vec3(2.0 + r, 4.0, 3.0 - r);
	return sqrt(dot(c * d, d)) / 3.0;
}

void main() {
	// grid   metric
	// A B C  x y z
	//   E F    o w
	vec3 E = P(0.0, 0.0);
	gl_FragColor = vec4(dist(E, P(-1.0, -1.0)), dist(E, P(0.0, -1.0)), dist(E, P(1.0, -1.0)), dist(E, P(1.0, 0.0)));
}

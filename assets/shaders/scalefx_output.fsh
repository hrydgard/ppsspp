/*
   ScaleFX by Sp00kyFox, 2017-03-01, ported to PPSSPP
   Pass 5 of 5: picks the color of each subpixel, at 3x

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

// sampler0: the tags from pass 4.
// sampler1: the original image.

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
varying vec2 v_texcoord0;

void main() {
	// grid   corners  mids
	//   B    x   y      x
	// D E F           w   y
	//   H    w   z      z
	vec2 pos = v_texcoord0 / u_texelDelta;
	vec2 center = (floor(pos) + 0.5) * u_texelDelta;
	vec2 fp = floor(3.0 * fract(pos));

	vec4 tags = floor(texture2D(sampler0, center) * 80.0 + 0.5);
	vec4 mid = floor((tags + 0.5) / 9.0);
	vec4 crn = tags - 9.0 * mid;

	float sp;
	if (fp.y < 0.5) {
		sp = fp.x < 0.5 ? crn.x : (fp.x < 1.5 ? mid.x : crn.y);
	} else if (fp.y < 1.5) {
		sp = fp.x < 0.5 ? mid.w : (fp.x < 1.5 ? 0.0 : mid.y);
	} else {
		sp = fp.x < 0.5 ? crn.w : (fp.x < 1.5 ? mid.z : crn.z);
	}

	// 0 = E, 1 = D, 2 = D0, 3 = F, 4 = F0, 5 = B, 6 = B0, 7 = H, 8 = H0
	vec2 res = vec2(0.0, 0.0);
	if (sp > 6.5) {
		res.y = sp - 6.0;
	} else if (sp > 4.5) {
		res.y = 4.0 - sp;
	} else if (sp > 2.5) {
		res.x = sp - 2.0;
	} else {
		res.x = -sp;
	}

	// The alpha marks recolored subpixels for scalefx_lines.fsh.
	gl_FragColor = vec4(texture2D(sampler1, center + res * u_texelDelta).rgb, sp > 0.5 ? 254.0 / 255.0 : 1.0);
}

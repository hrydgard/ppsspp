// xBRZ, multi-pass version for any output size. Pass 3 of 3: drawing the corners, at the output resolution.
// Based on the 4xBRZ shader (tex_4xbrz.csh) - Copyright (C) 2014-2016 DeSmuME team (GPL2+)
// Hyllians xBR-vertex code and texel mapping
// Copyright (C) 2011/2016 Hyllian - sergiogdb@gmail.com
// xBRZ itself is by Zenju.

// sampler0: the corner flags from pass 2.
// sampler1: the colors from pass 1.
//
// The fixed scale versions of xBRZ have a table of blend factors per scale, which are how much of each
// subpixel the shape covers. Here the coverage is computed from the shape's outline.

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

float flag(float flags, float bit) {
	return mod(floor(flags / bit), 2.0);
}

// How much of an output pixel is past the line dot(p, normal) = c. Scale is its size in input pixels, inverted.
float pastLine(vec2 p, vec2 normal, float c, float scale) {
	return clamp((dot(p, normal) - c) / length(normal) * scale + 0.5, 0.0, 1.0);
}

// Written for the bottom right corner, the others pass p rotated.
float coverage(float flags, vec2 p, float scale) {
	if (flag(flags, 2.0) == 0.0) {
		// Outside the circle that fits in the pixel.
		vec2 q = max(p - 0.5, 0.0);
		return clamp((length(q) - 0.5) * scale + 0.5, 0.0, 1.0) * step(0.0001, min(q.x, q.y));
	}
	float shallow = flag(flags, 4.0);
	float steep = flag(flags, 8.0);
	if (shallow + steep == 0.0) {
		return pastLine(p, vec2(1.0, 1.0), 1.5, scale);
	}
	return max(shallow * pastLine(p, vec2(1.0, 2.0), 2.0, scale), steep * pastLine(p, vec2(2.0, 1.0), 2.0, scale));
}

void main() {
	vec2 pos = v_texcoord0 / u_texelDelta;
	vec2 p = fract(pos);
	vec2 center = (floor(pos) + 0.5) * u_texelDelta;

	vec3 res = texture2D(sampler1, center).rgb;
	vec4 flags = floor(texture2D(sampler0, center) * 255.0 + 0.5);
	if (flags.x + flags.y + flags.z + flags.w == 0.0) {
		gl_FragColor = vec4(res, 1.0);
		return;
	}

	// The average of x and y, which doesn't depend on how the image is rotated.
	vec2 scale2 = u_texelDelta / u_pixelDelta;
	float scale = sqrt(scale2.x * scale2.y);
	vec2 dx = vec2(u_texelDelta.x, 0.0);
	vec2 dy = vec2(0.0, u_texelDelta.y);

	// In the order xBRZ blends them.
	if (flags.z > 0.0) {
		vec3 color = texture2D(sampler1, center + mix( dy,  dx, flag(flags.z, 16.0))).rgb;
		res = mix(res, color, coverage(flags.z, p, scale));
	}
	if (flags.y > 0.0) {
		vec3 color = texture2D(sampler1, center + mix( dx, -dy, flag(flags.y, 16.0))).rgb;
		res = mix(res, color, coverage(flags.y, vec2(1.0 - p.y, p.x), scale));
	}
	if (flags.x > 0.0) {
		vec3 color = texture2D(sampler1, center + mix(-dy, -dx, flag(flags.x, 16.0))).rgb;
		res = mix(res, color, coverage(flags.x, vec2(1.0 - p.x, 1.0 - p.y), scale));
	}
	if (flags.w > 0.0) {
		vec3 color = texture2D(sampler1, center + mix(-dx,  dy, flag(flags.w, 16.0))).rgb;
		res = mix(res, color, coverage(flags.w, vec2(p.y, 1.0 - p.x), scale));
	}
	gl_FragColor = vec4(res, 1.0);
}

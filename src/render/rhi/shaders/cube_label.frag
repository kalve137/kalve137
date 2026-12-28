// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#version 440

layout(location = 0) in vec2 at;
layout(location = 1) in vec4 tint;

layout(location = 0) out vec4 fragColor;

layout(binding = 1) uniform sampler2D labels;

const int taps = 4;

void main()
{
    vec2 across = dFdx(at);
    vec2 down = dFdy(at);
    float cover = 0.0;
    for (int row = 0; row < taps; ++row) {
        for (int column = 0; column < taps; ++column) {
            vec2 share = (vec2(float(column), float(row)) + 0.5) / float(taps) - 0.5;
            cover += textureLod(labels, at + across * share.x + down * share.y, 0.0).a;
        }
    }
    fragColor = vec4(tint.rgb, tint.a * cover / float(taps * taps));
}

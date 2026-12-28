// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#version 440

layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texel;
layout(location = 2) in vec4 color;

layout(location = 0) out vec2 at;
layout(location = 1) out vec4 tint;

layout(std140, binding = 0) uniform Frame {
    mat4 viewProjection;
};

void main()
{
    at = texel;
    tint = color;
    gl_Position = viewProjection * vec4(position, 0.0, 1.0);
}

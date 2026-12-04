#version 450

layout(push_constant) uniform Clear { uvec4 value; } clear;
layout(location = 0) out uvec4 color;

void main() { color = clear.value; }

#version 450

layout(push_constant) uniform Clear { ivec4 value; } clear;
layout(location = 0) out ivec4 color;

void main() { color = clear.value; }

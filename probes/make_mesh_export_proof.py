#!/usr/bin/env python3
"""Synthetic mesh-store capture proof, with no game data."""
import argparse
import json
from pathlib import Path
import struct
import subprocess

from capture_mesh_exports import capture


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    args = parser.parse_args()
    out = args.out
    out.mkdir(parents=True, exist_ok=True)
    source = '''#version 460
#extension GL_EXT_mesh_shader : require
layout(local_size_x=8)in;
layout(triangles,max_vertices=3,max_primitives=1)out;
layout(location=0)out vec3 test_vector[];
layout(location=1)flat out uint test_scalar[];
void main(){
    SetMeshOutputsEXT(3,1);
    uint v=gl_LocalInvocationIndex;
    if(v<3){
        vec2 xy[3]=vec2[3](vec2(-.2,-.4),vec2(.2,-.4),vec2(0,.4));
        gl_MeshVerticesEXT[v].gl_Position=vec4(xy[v]+vec2(float(gl_WorkGroupID.x)*.6-.3,0),.75,1);
        gl_MeshVerticesEXT[v].gl_Position.z=.25;
        test_vector[v]=vec3(float(v)+.125,float(gl_WorkGroupID.x)-.25,.75);
        test_vector[v].z=1.5;
        test_scalar[v]=0x12345600u+v;
    }
    if(v==0){
        gl_PrimitiveTriangleIndicesEXT[0]=uvec3(2,0,1);
        gl_PrimitiveTriangleIndicesEXT[0]=uvec3(0,1,2);
    }
}
'''
    mesh = out/'proof.mesh'
    mesh.write_text(source)
    baseline = out/'baseline.spv'
    subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', str(mesh), '-o', str(baseline)], check=True, capture_output=True)
    binary, metadata = capture(baseline.read_bytes())
    (out/'observed.spv').write_bytes(binary)
    varying, varying_metadata = capture(baseline.read_bytes(), locations=[0, 1])
    (out/'varying.spv').write_bytes(varying)
    try:
        capture(baseline.read_bytes(), locations=[9])
    except ValueError as error:
        assert 'locations were not found' in str(error)
    else:
        raise AssertionError('missing varying locations must reject observation')
    negative = out/'negative.mesh'
    negative.write_text(source.replace('.gl_Position.z=.25;', '.gl_Position.z=.5;'))
    subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', str(negative), '-o', str(out/'negative-source.spv')], check=True, capture_output=True)
    (out/'negative.spv').write_bytes(capture((out/'negative-source.spv').read_bytes())[0])
    for p in [baseline, out/'observed.spv', out/'varying.spv', out/'negative.spv']:
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(p)], check=True)
    try:
        capture(binary)
    except ValueError as error:
        assert 'binding already exists' in str(error)
    else:
        raise AssertionError('a second observer must reject its occupied binding')
    partial = out/'invalid-partial.mesh'
    partial.write_text(source.replace('gl_PrimitiveTriangleIndicesEXT[0]=uvec3(0,1,2);', 'gl_PrimitiveTriangleIndicesEXT[0].x=0;'))
    subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', str(partial), '-o', str(out/'invalid-partial.spv')], check=True, capture_output=True)
    try:
        capture((out/'invalid-partial.spv').read_bytes())
    except ValueError as error:
        assert 'partial primitive-index writes' in str(error)
    else:
        raise AssertionError('partial index writes must reject observation')
    fragment = out/'mesh-isolate.frag'
    fragment.write_text('#version 460\nlayout(location=0)out vec4 result;void main(){result=vec4(1);}\n')
    subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', str(fragment), '-o', str(out/'mesh-isolate.frag.spv')], check=True, capture_output=True)
    for name, groups, stride in [('complete', 2, metadata['words_per_group']),
                                 ('short', 1, metadata['words_per_group']),
                                 ('varying', 2, varying_metadata['words_per_group'])]:
        words = [0]*64+[0xcdcdcdcd]*(groups*stride)
        data = struct.pack('<'+'I'*len(words), *words)
        (out/(name+'.output.bin')).write_bytes(data)
        (out/(name+'.tsv')).write_text(f'args 2 0 0 0\nbuffer 7 31 7 0 {len(data)} output.bin\n')
    metadata['groups'] = 2
    (out/'metadata.json').write_text(json.dumps(metadata, indent=2)+'\n')
    (out/'varying.json').write_text(json.dumps(varying_metadata, indent=2)+'\n')
    print(json.dumps(metadata))


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""Guard captured 32-bit physical memory operations without rebuilding shader math.

Binding 30: uint fault count at byte 0, then up to 32 {uint64 start, end}
Vulkan address ranges at byte 16. With --restrict-writes, bytes 4 and 8
hold the writable range bitmask and a sticky fault flag. The guard refuses
uncaptured accesses and guards atomic add and unsigned max, preserving each
operation's original scope, semantics and result.
"""
import argparse
from pathlib import Path
import subprocess
import sys

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'nxnative/dm/android/tools'))
import hmma_spv as spv

MARKER='dm_replay_raw_guard_v1'
WRITE_MARKER='dm_replay_raw_guard_writes_v1'
UINT_ATOMICS={234, 239}  # OpAtomicIAdd, OpAtomicUMax

def ins(op,*args):return [((len(args)+1)<<16)|op,*args]

def guard(binary, ranges=16, restrict_writes=False):
    if not 1<=ranges<=32:raise ValueError('guard requires 1..32 captured ranges')
    m=spv.Module(binary)
    # The guard counts failures across workgroups using Device-scope atomics.
    # Cooperative matrix shaders use the Vulkan memory model, where that scope
    # needs an explicit capability (the replay enables the corresponding feature).
    if any(x[0]&65535==14 and x[2]==3 for x in m.ins):
        if not any(x[0]&65535==17 and x[1]==5346 for x in m.ins):
            m.ins.insert(0,ins(17,5346))
    if not m.entry or m.entry[1]!=5:raise ValueError('only compute capture is supported')
    if any(d.get(33)==[30] and d.get(34,[0])==[0] for d in m.decos.values()):raise ValueError('guard binding 30 is occupied')
    result_types={x[2]:x[1] for x in m.ins if len(x)>2 and x[1] in m.types and (x[0]&65535)>39}
    def physical(ident):
        ty=m.types.get(result_types.get(ident,0),[])
        return len(ty)==4 and ty[0]&65535==32 and ty[2]==5349
    accesses={}
    for x in m.ins:
        op=x[0]&65535
        if op in (61,62) or op in UINT_ATOMICS:
            pointer=x[1] if op==62 else x[3]
            if physical(pointer):
                ty=m.types[result_types[pointer]][3]
                if m.int_type(ty)!=(32,0):raise ValueError('only uint32 physical memory is supported')
                if op in UINT_ATOMICS:
                    if len(x)!=7 or x[1]!=ty:
                        raise ValueError('unsupported uint32 physical atomic operands')
                    accesses[id(x)]=(op,x[4],x[5])
                else:
                    memory=x[4:] if op==61 else x[3:]
                    if memory!=[2,4]:raise ValueError('only Aligned 4 physical memory is supported')
                    accesses[id(x)]=(op,)
        elif op in (63,64,*range(227,243),318,319):
            pointers=x[1:3] if op in (63,64) else [x[1] if op in (228,319) else x[3]]
            if any(physical(v) for v in pointers):raise ValueError('physical atomic/copy requires a separate capture contract')
    if not accesses:raise ValueError('no supported physical accesses')
    u32=m.add_type(21,32,0);u64=m.add_type(21,64,0);boolean=m.add_type(20);void=m.add_type(19)
    zero=m.add_const(u32,0);one=m.add_const(u32,1);sixteen=m.add_const(u32,16)
    vector=m.add_type(23,u64,2);array=m.add_type(28,vector,sixteen)
    if restrict_writes:
        block=m.add_type(30,u32,u32,u32,array)
        members=[0,4,8,16]
    else:
        block=m.add_type(30,u32,array)
        members=[0,16]
    range_member=m.add_const(u32,len(members)-1)
    sticky_member=m.add_const(u32,2) if restrict_writes else None
    ptr=m.add_type(32,12,block)
    pu32=m.add_type(32,12,u32);pu64=m.add_type(32,12,u64)
    variable=m.new_id();m._insert_decl(ins(59,ptr,variable,12))
    decorations=[ins(71,array,6,16),ins(71,block,2)]
    decorations.extend(ins(72,block,i,35,offset) for i,offset in enumerate(members))
    decorations.extend((ins(71,variable,34,0),ins(71,variable,33,30)))
    at=next(i for i,x in enumerate(m.ins) if 19<=x[0]&65535<=39)
    m.ins[at:at]=decorations
    # Interface operands are mandatory for SPIR-V 1.4+ resources.
    if m.header[1]>=0x10400:m.entry.append(variable);m.entry[0]+=1<<16
    false=m.new_id();m._insert_decl(ins(42,boolean,false))
    zero64=m.new_id();m._insert_decl(ins(43,u64,zero64,0,0))
    mask=m.new_id();m._insert_decl(ins(43,u64,mask,3,0))
    four=m.new_id();m._insert_decl(ins(43,u64,four,4,0))
    wrappers={};functions=[]
    for key in sorted(set(accesses.values())):
        op,*memory_order=key
        has_value=op!=61
        function_type=m.add_type(33,void if op==62 else u32,u64,*([u32] if has_value else []))
        function=m.new_id();wrappers[key]=function;address=m.new_id();value=m.new_id() if has_value else None
        body=[ins(54,void if op==62 else u32,function,2,function_type),ins(55,u64,address)]
        if value is not None:body.append(ins(55,u32,value))
        label=m.new_id();body.append(ins(248,label))
        def emit(code,ty,*args,output=body):
            ident=m.new_id();output.append(ins(code,ty,ident,*args));return ident
        end_address=emit(128,u64,address,four);valid=false
        writable=None
        if restrict_writes and has_value:
            writable=emit(61,u32,emit(65,pu32,variable,one))
        for i in range(ranges):
            index=m.add_const(u32,i)
            low_ptr=emit(65,pu64,variable,range_member,index,zero)
            high_ptr=emit(65,pu64,variable,range_member,index,one)
            low=emit(61,u64,low_ptr);high=emit(61,u64,high_ptr)
            inside=emit(167,boolean,emit(174,boolean,address,low),emit(178,boolean,end_address,high))
            inside=emit(167,boolean,inside,emit(174,boolean,end_address,address))
            if writable is not None:
                bit=m.add_const(u32,1<<i)
                permitted=emit(171,boolean,emit(199,u32,writable,bit),zero)
                inside=emit(167,boolean,inside,permitted)
            valid=emit(166,boolean,valid,inside)
        aligned=emit(170,boolean,emit(199,u64,address,mask),zero64)
        valid=emit(167,boolean,valid,aligned)
        yes,no,merge=m.new_id(),m.new_id(),m.new_id()
        body.extend([ins(247,merge,0),ins(250,valid,yes,no),ins(248,yes)])
        physical_pointer=m.add_type(32,5349,u32);target=emit(120,physical_pointer,address)
        if op==62:body.append(ins(62,target,value,2,4));loaded=None
        elif op in UINT_ATOMICS:loaded=emit(op,u32,target,*memory_order,value)
        else:loaded=emit(61,u32,target,2,4)
        body.extend([ins(249,merge),ins(248,no)])
        fault=emit(65,pu32,variable,zero);emit(234,u32,fault,one,zero,one)
        if sticky_member is not None:
            sticky=emit(65,pu32,variable,sticky_member)
            emit(241,u32,sticky,one,zero,one)
        body.extend([ins(249,merge),ins(248,merge)])
        if loaded is None:body.append(ins(253))
        else:body.append(ins(254,emit(245,u32,loaded,yes,zero,no)))
        body.append(ins(56));functions.extend(body)
    output=[]
    for x in m.ins:
        key=accesses.get(id(x))
        if key is None:
            output.append(x)
            continue
        op=key[0]
        pointer=x[1] if op==62 else x[3]
        values=x[2:3] if op==62 else x[6:7] if op in UINT_ATOMICS else []
        address=m.new_id();output.append(ins(117,u64,address,pointer))
        output.append(ins(57,void if op==62 else u32,m.new_id() if op==62 else x[2],wrappers[key],address,*values))
    m.ins=output+functions
    names=next(i for i,x in enumerate(m.ins) if x[0]&65535 in (71,72,19))
    # The marker is a debug name and does not change the original arithmetic.
    m.ins.insert(names,ins(5,variable,*spv.lit_string(WRITE_MARKER if restrict_writes else MARKER)))
    return m.data(),len(accesses)

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('input',type=Path);p.add_argument('output',type=Path);p.add_argument('--ranges',type=int,default=16)
    p.add_argument('--restrict-writes',action='store_true');a=p.parse_args()
    binary,count=guard(a.input.read_bytes(),a.ranges,a.restrict_writes);a.output.write_bytes(binary)
    subprocess.run(['spirv-val','--target-env','vulkan1.2',str(a.output)],check=True)
    print(f'guarded {count} physical access sites')

if __name__=='__main__':main()

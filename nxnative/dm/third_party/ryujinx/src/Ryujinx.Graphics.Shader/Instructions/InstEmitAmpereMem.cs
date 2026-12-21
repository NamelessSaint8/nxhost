using Ryujinx.Graphics.Shader.Decoders;
using Ryujinx.Graphics.Shader.IntermediateRepresentation;
using Ryujinx.Graphics.Shader.Translation;
using System.Collections.Generic;
using System.Numerics;
using static Ryujinx.Graphics.Shader.Instructions.InstEmitAluHelper;
using static Ryujinx.Graphics.Shader.Instructions.InstEmitHelper;
using static Ryujinx.Graphics.Shader.IntermediateRepresentation.OperandHelper;

namespace Ryujinx.Graphics.Shader.Instructions
{
    // Ampere attribute, memory and texture instructions. Field positions: Mesa NAK sm70_encode.rs (OpIpa, OpALd, OpASt, OpLd, OpSt, OpAtom, OpTex ...).
    static partial class InstEmit
    {
        public static void RegisterAmpereMemory(AmpereRegistrar x)
        {
            const InstProps N = InstProps.None;

            x(AmpereOpcodes.Ipa, InstName.Ipa, AIpa, N);
            x(AmpereOpcodes.IpaIdx, InstName.Ipa, AIpa, N);
            x(0x3ad, InstName.Ald, ALdTram, N);
            x(AmpereOpcodes.Ald, InstName.Ald, AAld, N);
            x(AmpereOpcodes.Ast, InstName.Ast, AAst, N, writesRd: false);
            x(0x925, InstName.Pixld, APixld, N);
            x(0x582, InstName.Ldc, ALdc, N);

            x(0x981, InstName.Ldg, ALdg, N);
            x(0x381, InstName.Ldg, ALdg, N);
            x(0x986, InstName.Stg, AStg, N, writesRd: false);
            x(0x386, InstName.Stg, AStg, N, writesRd: false);
            x(0x98e, InstName.Red, ARed, N, writesRd: false);
            x(0x9a8, InstName.Atom, AAtomg, N);
            x(0x3a8, InstName.Atom, AAtomg, N);
            x(AmpereOpcodes.Ldl, InstName.Ldl, ALdLocalShared, N);
            x(0x984, InstName.Lds, ALdLocalShared, N);
            x(0x387, InstName.Stl, AStLocalShared, N, writesRd: false);
            x(0x987, InstName.Stl, AStLocalShared, N, writesRd: false);
            x(0x388, InstName.Sts, AStLocalShared, N, writesRd: false);
            x(0x988, InstName.Sts, AStLocalShared, N, writesRd: false);
            x(0x38c, InstName.Atoms, AAtoms, N);
            x(0x38d, InstName.Atoms, AAtomsCas, N);
            x(0xf8c, InstName.Atoms, AAtomsOne, N, writesRd: false);
            x(0x992, InstName.Membar, AMembar, N, writesRd: false);
            x(0x9ab, InstName.Membar, AErrbar, N, writesRd: false);

            x(0xb60, InstName.Tex, ATex, InstProps.Tex);
            x(0x361, InstName.Tex, ATex, InstProps.Tex);
            x(0xf60, InstName.Tex, ATex, InstProps.Tex);
            x(0xb66, InstName.Tld, ATex, InstProps.Tex);
            x(0x367, InstName.Tld, ATex, InstProps.Tex);
            x(0xf66, InstName.Tld, ATex, InstProps.Tex);
            x(0xb63, InstName.Tld4, ATex, InstProps.Tex);
            x(0x364, InstName.Tld4, ATex, InstProps.Tex);
            x(0xf63, InstName.Tld4, ATex, InstProps.Tex);
            x(0xb69, InstName.Tmml, ATex, InstProps.Tex);
            x(0xf69, InstName.Tmml, ATex, InstProps.Tex);
            x(0xb6c, InstName.Txd, ATex, InstProps.Tex);
            x(0x36d, InstName.Txd, ATex, InstProps.Tex);
            x(0xf6c, InstName.Txd, ATex, InstProps.Tex);
            x(0xb6f, InstName.Txq, ATxq, InstProps.Tex);
            x(0x370, InstName.Txq, ATxq, InstProps.Tex);
            x(0xf6f, InstName.Txq, ATxq, InstProps.Tex);
            x(0xb97, InstName.Suld, ASurface, N);
            x(0xb99, InstName.Suld, ASurface, N);
            x(0x998, InstName.Suld, ASurface, N);
            x(0xb9b, InstName.Sust, ASurface, N, writesRd: false);
            x(0xb9d, InstName.Sust, ASurface, N, writesRd: false);
            x(0x99c, InstName.Sust, ASurface, N, writesRd: false);
            x(0xf9b, InstName.Sust, ASurface, N, writesRd: false);
            x(0x593, InstName.Suatom, ASuatom, N);
            x(0x394, InstName.Suatom, ASuatom, N);
            x(0x59f, InstName.Sured, ASured, N, writesRd: false);
            x(0x3a0, InstName.Sured, ASured, N, writesRd: false);
            x(0x923, InstName.Isberd, AIsbe, N);
            x(0x927, InstName.Isberd, AIsbe, N, writesRd: false);
            x(0xb1d, InstName.Bar, ABar, N, writesRd: false);
        }

        // ---- attributes ----

        // IPA Rd, a[addr] (0x326) or a[URa + addr] (0x526, the index a uniform register at 24..30): addr 64..72 in words, sample location 76..78 (default,
        // centroid, offset), frequency 78..80 (pass, constant, state). Like Maxwell's IPA.PASS, a perspective attribute is read divided by w: the shader
        // multiplies by 1 / a[0x7c] itself.
        public static void AIpa(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            int addr = x.Bits(64, 72) << 2;
            bool bridge = context.TranslatorContext.GpuAccessor.QueryAmpereAttributeBridge();
            Operand offset = null;

            if (x.Bits(76, 78) == 2)
            {
                // PASS reads reciprocal W or the affine numerator of a perspective attribute.
                // EmitIpa applies the reciprocal-W factor before offsetting the value.
                bool affine = context.TranslatorContext.Definitions.Stage == ShaderStage.Fragment && x.Bits(78, 80) == 0 &&
                    (addr == AttributeConsts.PositionReciprocalW ||
                     addr is >= AttributeConsts.UserAttributeBase and < AttributeConsts.UserAttributeEnd);
                if ((!bridge && !affine) || x.Opcode == AmpereOpcodes.IpaIdx)
                {
                    throw AFail(context, "IPA at an offset");
                }
                offset = Register(x.Rb, RegisterType.Gpr);
            }

            // RE Engine expands the A and B terms in its raw-vertex blend.
            // The geometry stage supplies the screen-linear lambda / clip-w
            // numerators so the fragment can apply its own reciprocal W.
            if (addr is 0x3b8 or 0x3bc)
            {
                if (!bridge || x.Bits(78, 80) != 0 || x.Opcode != AmpereOpcodes.Ipa)
                {
                    throw AFail(context, "unsupported Ampere barycentric input");
                }
                Operand value = context.Load(StorageKind.Input, IoVariable.UserDefined,
                    Const(AttributeConsts.WeightedBarycentricLocation), Const(addr == 0x3bc ? 0 : 1));
                ASet(context, x, OffsetAmpereInterpolator(context, value, offset));
                return;
            }
            Operand idxAddress = null;

            if (x.Opcode == AmpereOpcodes.IpaIdx)
            {
                idxAddress = context.IAdd(Register(x.Bits(24, 30), RegisterType.Uniform), Const(addr));
            }

            IpaOp ipaOp = x.Bits(78, 80) == 1 ? IpaOp.Constant : IpaOp.Pass;

            EmitIpa(context, idxAddress, addr, ipaOp, RegisterConsts.RegisterZeroIndex, false, x.Rd, offset);
        }

        private static Operand OffsetAmpereInterpolator(EmitterContext context, Operand value, Operand offset)
        {
            if (offset == null || offset.Type == OperandType.Register && offset.Value == RegisterConsts.RegisterZeroIndex)
            {
                return value;
            }
            Operand dx = context.FPMultiply(context.IConvertS32ToFP32(context.BitfieldExtractS32(offset, Const(8), Const(4))), ConstF(1f / 16));
            Operand dy = context.FPMultiply(context.IConvertS32ToFP32(context.BitfieldExtractS32(offset, Const(24), Const(4))), ConstF(1f / 16));
            Operand dvdx = context.Add(Instruction.Ddx, Local(), value);
            Operand dvdy = context.Add(Instruction.Ddy, Local(), value);
            return context.FPFusedMultiplyAdd(dvdy, dy, context.FPFusedMultiplyAdd(dvdx, dx, value));
        }

        private static void ALdTram(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            int addr = (x.Bits(64, 72) << 2) - AttributeConsts.UserAttributeBase;
            if (!context.TranslatorContext.GpuAccessor.QueryAmpereAttributeBridge() ||
                context.TranslatorContext.Definitions.Stage != ShaderStage.Fragment ||
                context.TranslatorContext.Definitions.IaIndexing ||
                (uint)addr >= AttributeConsts.UserAttributesCount * 16 ||
                x.Bits(24, 30) != RegisterConsts.UniformZeroIndex || !x.Bit(91))
            {
                throw AFail(context, "unsupported LDTRAM input");
            }
            int location = AttributeConsts.RawVertexLocation + (addr >> 4) * 3;
            int component = (addr >> 2) & 3;
            int vertex = x.Bit(72) ? 2 : 0;
            int count = vertex == 2 ? 1 : 2;
            for (int i = 0; i < count && x.Rd + i < RegisterConsts.RegisterZeroIndex; i++)
            {
                Operand value = context.Load(StorageKind.Input, IoVariable.UserDefined, Const(location + vertex + i), Const(component));
                context.Copy(ADestReg(x.Rd + i, uniform: false), value);
            }
        }

        // Geometry and tessellation stages. OUT (opcode 0x124 in the ALU forms): Rd = the new output handle, Ra the old, the stream in the second source; 78..80 emit (1),
        // cut (2) or both, none being OUTFINAL. ISBERD Rd, [Ra]: the stage buffer entry of a vertex, which only ALD reads: Ra passes through, as on Maxwell. A geometry shader
        // that ends its output through an exit stub sets it up first: LEPC R, R + offset → 0x357 installs it as the address EXIT continues at, and the stub runs OUTFINAL
        // and 0x957 before its own EXIT. Per thread, with no output to finish, EXIT just ends the invocation: LEPC writes its own address (only the stub setup reads it),
        // and 0x357 and 0x957 do nothing (Donkey Kong Bananza's geometry shader 5d537f7630ec3671, which writes its primitives to memory with ATOMG / STG and emits none)
        public static void RegisterAmpereGeometry(AmpereAluRegistrar alu, AmpereRegistrar x)
        {
            const InstProps N = InstProps.None;

            alu(0x124, InstName.Out, AOut);
            x(0x923, InstName.Isberd, AIsberd, N);
            x(0x34e, InstName.Lepc, ALepc, N);
            x(0x357, InstName.Nop, ANop, N, writesRd: false);
            x(0x957, InstName.Nop, ANop, N, writesRd: false);
        }

        public static void AOut(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            int type = x.Bits(78, 80);

            if (type != 0)
            {
                EmitOut(context, (type & 1) != 0, (type & 2) != 0);
            }

            if (x.Rd < RegisterConsts.RegisterZeroIndex)
            {
                context.Copy(Register(x.Rd, RegisterType.Gpr), AGpr(x.Ra));
            }
        }

        public static void AIsberd(EmitterContext context)
        {
            // Geometry registers this opcode after the memory table. NVN2 uses
            // the same opcode for real task/mesh stage-buffer reads.
            if (context.TranslatorContext.GpuAccessor.QueryAmpereStageBuffers() != null)
            {
                AIsbe(context);
                return;
            }
            AmpereOp x = new(context.CurrOp);

            if (x.Rd < RegisterConsts.RegisterZeroIndex)
            {
                context.Copy(Register(x.Rd, RegisterType.Gpr), AGpr(x.Ra));
            }
        }

        public static void ALepc(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);

            if (x.Rd < RegisterConsts.RegisterZeroIndex)
            {
                context.Copy(Register(x.Rd, RegisterType.Gpr), Const((int)context.CurrOp.Address));
            }

            if (x.Rd + 1 < RegisterConsts.RegisterZeroIndex)
            {
                context.Copy(Register(x.Rd + 1, RegisterType.Gpr), Const(0));
            }
        }

        // ALD Rd, a[Ra + addr], vtx: addr 40..50, vertex 32..40, count - 1 74..76, patch 76, physical (Ra the whole address) 77, output 79
        public static void AAld(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);

            if (context.TranslatorContext.GpuAccessor.QueryAmpereStageBuffers() != null &&
                !x.Bit(77) && !x.Bit(79) && x.Ra == RegisterConsts.RegisterZeroIndex && x.Bits(40, 50) == AttributeConsts.VertexId && x.Bits(74, 76) == 0)
            {
                // In the NVN2 task/mesh input region VERTEX_ID identifies the workgroup.
                context.Copy(Register(x.Rd, RegisterType.Gpr), context.Load(StorageKind.Input, IoVariable.CtaId, null, Const(0)));
                return;
            }

            if (!x.Bit(77) && x.Ra != RegisterConsts.RegisterZeroIndex)
            {
                throw AFail(context, "ALD with an offset register and an address");
            }

            EmitAld(context, x.Rd, x.Ra, x.Rb, x.Bits(40, 50), x.Bits(74, 76), x.Bit(76), x.Bit(79), x.Bit(77));
        }

        // AST a[Ra + addr], data (32..40), vtx (64..72)
        public static void AAst(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);

            if (!x.Bit(77) && x.Ra != RegisterConsts.RegisterZeroIndex)
            {
                throw AFail(context, "AST with an offset register and an address");
            }

            EmitAst(context, x.Ra, x.Rb, x.Bits(40, 50), x.Bits(74, 76), x.Bit(76), x.Bit(77));
        }

        // PIXLD.MY_INDEX reads the fragment's sample ID.
        public static void APixld(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            if (x.Bits(78, 81) != 3 || x.Bits(81, 84) != RegisterConsts.PredicateTrueIndex ||
                x.Field(24, 64) != 0 || context.TranslatorContext.Definitions.Stage != ShaderStage.Fragment)
            {
                throw AFail(context, "unsupported pixel load mode or address");
            }

            ASet(context, x, context.Load(StorageKind.Input, IoVariable.SampleId), false);
        }

        // ---- global memory ----

        // The 64-bit address of a global access: Ra (a pair with bit raPairBit, else 32 bits) plus a uniform register pair at urLo (a pair with bit 72) in
        // the uniform form (bit 91), plus the signed offset (40..64). The low word stays (UR + Ra + offset), the form Ryujinx's global-to-storage pass
        // traces back to a storage buffer table entry in c[0].
        private static (Operand Low, Operand High) AGlobalAddress(EmitterContext context, AmpereOp x, int raPairBit, int urLo, int extraOffset)
        {
            bool uniformForm = x.Bit(91);
            bool raPair = uniformForm ? x.Bit(raPairBit) : x.Bit(72);
            int offset = (int)x.SignedField(40, 64) + extraOffset;

            Operand lo = Register(x.Ra, RegisterType.Gpr);
            Operand hi = raPair && x.Ra != RegisterConsts.RegisterZeroIndex ? Register(x.Ra + 1, RegisterType.Gpr) : Const(0);

            if (uniformForm)
            {
                int ur = x.Bits(urLo, urLo + 6);

                if (ur != RegisterConsts.UniformZeroIndex)
                {
                    Operand uLo = Register(ur, RegisterType.Uniform);
                    Operand uHi = x.Bit(72) ? Register(ur + 1, RegisterType.Uniform) : Const(0);

                    Operand sum = context.IAdd(uLo, lo);
                    Operand carry = context.ConditionalSelect(context.ICompareLessUnsigned(sum, uLo), Const(1), Const(0));

                    hi = context.IAdd(context.IAdd(uHi, hi), carry);
                    lo = sum;
                }
            }

            if (offset != 0)
            {
                Operand sum = context.IAdd(lo, Const(offset));
                Operand carry = offset > 0
                    ? context.ConditionalSelect(context.ICompareLessUnsigned(sum, lo), Const(1), Const(0))
                    : context.ConditionalSelect(context.ICompareGreaterUnsigned(sum, lo), Const(-1), Const(0));

                hi = context.IAdd(hi, carry);
                lo = sum;
            }

            return (lo, hi);
        }

        // LDG Rd, [Ra + UR + offset]: size 73..76; the uniform form (0x981) loads only where its predicate (64..67, stored as 7 - P; 67 inverts) holds,
        // and is zero elsewhere
        public static void ALdg(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            LsSize size = (LsSize)x.Bits(73, 76);
            int count = GetVectorCount(size);
            StorageKind storageKind = GetStorageKind(size);

            Operand pred = null;

            if (x.Opcode == 0x981)
            {
                int p = 7 - x.Bits(64, 67);

                if (p != RegisterConsts.PredicateTrueIndex || x.Bit(67))
                {
                    Operand pr = Register(p, RegisterType.Predicate);
                    pred = x.Bit(67) ? context.BitwiseNot(pr) : pr;
                }
            }

            Operand lblSkip = null;

            if (pred != null)
            {
                for (int index = 0; index < count && x.Rd + index < RegisterConsts.RegisterZeroIndex; index++)
                {
                    context.Copy(Register(x.Rd + index, RegisterType.Gpr), Const(0));
                }

                lblSkip = Label();
                context.BranchIfFalse(lblSkip, pred);
            }

            // The address is read once, before any result is written (the destination may be the address register: LDG.128 R0, [R0.64])
            (Operand[] los, Operand[] his) = (new Operand[count], new Operand[count]);

            for (int index = 0; index < count; index++)
            {
                (los[index], his[index]) = AGlobalAddress(context, x, 90, 32, index * 4);
            }

            for (int index = 0; index < count; index++)
            {
                if (x.Rd + index >= RegisterConsts.RegisterZeroIndex)
                {
                    break;
                }

                context.Copy(Register(x.Rd + index, RegisterType.Gpr), context.Load(storageKind, los[index], his[index]));
            }

            if (lblSkip != null)
            {
                context.MarkLabel(lblSkip);
            }
        }

        // STG [Ra + UR + offset], Rb: UR at 64 in the uniform form (0x986)
        public static void AStg(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            LsSize size = (LsSize)x.Bits(73, 76);

            if (size > LsSize.B128)
            {
                throw AFail(context, $"STG size {size}");
            }

            int count = GetVectorCount(size);
            StorageKind storageKind = GetStorageKind(size);

            for (int index = 0; index < count; index++)
            {
                bool isRz = x.Rb + index >= RegisterConsts.RegisterZeroIndex;
                Operand value = isRz ? Const(0) : Register(x.Rb + index, RegisterType.Gpr);

                (Operand lo, Operand hi) = AGlobalAddress(context, x, 90, 64, index * 4);

                context.Store(storageKind, lo, hi, value);
            }
        }

        // RED [Ra + UR + offset], Rb: type 73..76, operation 87..90
        public static void ARed(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            (Operand lo, Operand hi) = AGlobalAddress(context, x, 90, 64, 0);

            EmitAtomicOp(context, StorageKind.GlobalMemory, (AtomOp)x.Bits(87, 90), (AtomSize)x.Bits(73, 76), lo, hi, Register(x.Rb, RegisterType.Gpr));
        }

        // ATOMG Rd, [Ra + UR + offset], Rb: operation 87..91; the uniform form keeps Ra's pair bit at 70
        public static void AAtomg(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            (Operand lo, Operand hi) = AGlobalAddress(context, x, 70, 64, 0);

            Operand res = EmitAtomicOp(context, StorageKind.GlobalMemory, (AtomOp)x.Bits(87, 91), (AtomSize)x.Bits(73, 76), lo, hi, Register(x.Rb, RegisterType.Gpr));

            ASet(context, x, res);
        }

        // ATOMS Rd, [Ra + offset], Rb: as ATOMG (operation 87..91, size 73..76) on shared memory, the byte offset at 40..64 as LDS's. Compute only
        public static void AAtoms(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            Operand ra = x.Ra >= RegisterConsts.RegisterZeroIndex ? Const(0) : AStride(context, x, Register(x.Ra, RegisterType.Gpr));
            Operand offset = context.ShiftRightU32(context.IAdd(ra, Const((int)x.SignedField(40, 64))), Const(2));
            Operand value = x.Rb >= RegisterConsts.RegisterZeroIndex ? Const(0) : Register(x.Rb, RegisterType.Gpr);
            Operand res = EmitAtomicOp(context, StorageKind.SharedMemory, (AtomOp)x.Bits(87, 91), (AtomSize)x.Bits(73, 76), Const(context.ResourceManager.SharedMemoryId), offset, value);

            ASet(context, x, res);
        }

        // 0xf8c: ATOMS with no data register and no result, on [Ra + offset] as 0x38c's: counts one. Stellar Blade's 256-bin counting shader (c7907bd589c55a4e:
        // each thread clears 10 counters, runs this on counter texel * 10 + thread % 10 for four texels a pass, then adds each row of 10 into an image) has
        // nothing else it could add. All 5 uses in the game have Rd RZ, the uniform register at 64..70 URZ, operation 10 at 87..91 and size 0; the
        // meaning is read from that shader, not from a disassembler, so any other encoding stays unimplemented
        public static void AAtomsOne(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            if (x.Rd != RegisterConsts.RegisterZeroIndex || x.Bits(64, 70) != RegisterConsts.UniformZeroIndex || x.Bits(87, 91) != 10 || x.Bits(73, 76) != 0)
            {
                AUnsupported(context);
            }

            Operand ra = x.Ra >= RegisterConsts.RegisterZeroIndex ? Const(0) : AStride(context, x, Register(x.Ra, RegisterType.Gpr));
            Operand offset = context.ShiftRightU32(context.IAdd(ra, Const((int)x.SignedField(40, 64))), Const(2));

            context.AtomicAdd(StorageKind.SharedMemory, Const(context.ResourceManager.SharedMemoryId), offset, Const(1));
        }

        // MEMBAR: the order of this thread's memory operations
        public static void AMembar(EmitterContext context)
        {
            context.MemoryBarrier();
        }

        // ERRBAR, after a MEMBAR: waits for errors of earlier memory operations to be reported, which here is nothing to do
        public static void AErrbar(EmitterContext context)
        {
        }

        // ATOMS.CAS Rd, [Ra + offset], Rb (expected), Rc (new value): Rd = 1 when the swap happened, not the old value (Fire Emblem Fortune's Weave's only use is a retry loop for a float add that repeats until Rd == 1).
        // Only the 32-bit form (operation 3 at 87..91, size 0) occurs
        public static void AAtomsCas(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            Operand ra = x.Ra >= RegisterConsts.RegisterZeroIndex ? Const(0) : AStride(context, x, Register(x.Ra, RegisterType.Gpr));
            Operand offset = context.ShiftRightU32(context.IAdd(ra, Const((int)x.SignedField(40, 64))), Const(2));
            Operand expected = context.Copy(x.Rb >= RegisterConsts.RegisterZeroIndex ? Const(0) : Register(x.Rb, RegisterType.Gpr));
            Operand value = x.Rc >= RegisterConsts.RegisterZeroIndex ? Const(0) : Register(x.Rc, RegisterType.Gpr);
            Operand old = context.AtomicCompareAndSwap(StorageKind.SharedMemory, Const(context.ResourceManager.SharedMemoryId), offset, expected, value);

            ASet(context, x, context.ConditionalSelect(context.ICompareEqual(old, expected), Const(1), Const(0)));
        }

        // ---- local and shared memory ----

        // A shared or local address register's stride, bits 78..79: it counts elements of 1, 4, 8 or 16 bytes (Fire Emblem Fortune's Weave has 1 on all its 32-bit and 2 on all its 64-bit accesses with a
        // register, whose code bounds that register by the element count; 3 by the pattern, not seen)
        private static Operand AStride(EmitterContext context, AmpereOp x, Operand ra)
        {
            int stride = x.Bits(78, 80);

            return stride == 0 ? ra : context.ShiftLeft(ra, Const(stride + 1));
        }

        // The 32-bit address of a local / shared access: Ra by its stride, plus the uniform register (at urLo in the uniform form, bit 91)
        private static Operand ALocalAddress(EmitterContext context, AmpereOp x, int urLo, bool stride = true)
        {
            Operand addr = x.Ra == RegisterConsts.RegisterZeroIndex ? Const(0) : Register(x.Ra, RegisterType.Gpr);
            if (stride) addr = AStride(context, x, addr);

            if (x.Bit(91) && x.Bits(urLo, urLo + 6) != RegisterConsts.UniformZeroIndex)
            {
                addr = context.IAdd(addr, Register(x.Bits(urLo, urLo + 6), RegisterType.Uniform));
            }

            return addr;
        }

        // LDL / LDS Rd, [Ra + UR + offset]: UR at 32, size 73..76, offset 40..64
        public static void ALdLocalShared(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            StorageKind kind = x.Opcode == AmpereOpcodes.Ldl ? StorageKind.LocalMemory : StorageKind.SharedMemory;

            EmitLoad(context, kind, (LsSize2)x.Bits(73, 76), ALocalAddress(context, x, 32), x.Rd, (int)x.SignedField(40, 64));
        }

        // STL / STS [Ra + UR + offset], Rb: UR at 64
        public static void AStLocalShared(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            StorageKind kind = x.Opcode is 0x387 or 0x987 ? StorageKind.LocalMemory : StorageKind.SharedMemory;

            EmitStore(context, kind, (LsSize2)x.Bits(73, 76), ALocalAddress(context, x, 64), x.Rb, (int)x.SignedField(40, 64));
        }

        // ---- surfaces ----

        // SULD Rd, [Ra] (0xb97 formatted with a channel mask at 72..76, 0xb99 binary with a size at 73..76) and SUST [Ra], Rb (0xb9b, 0xb9d): the handle as
        // a texture's (40..59), the dimension at 61..64 (1D, 1D buffer, 1D array, 2D, 2D array, 3D: Maxwell's SuDim). 0xf9b is 0xb9b with the handle in a
        // uniform register (40..46, as TEX 0xf60): 90 of Stellar Blade's compute shaders, among them Unreal's patch of the volumetric lightmap's indirection
        // texture (0b951b24d840eed2); without it every brick size reads 0 and what the lightmap lights divides by it and turns NaN
        public static void ASurface(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            bool load = x.Opcode is 0xb97 or 0xb99 or 0x998;
            bool uniformHandle = x.Opcode == 0xf9b;
            bool bindless = uniformHandle || x.Opcode is 0x998 or 0x99c;
            bool formatted = bindless || x.Opcode is 0xb97 or 0xb9b;
            SuDim dim = (SuDim)x.Bits(61, 64);
            SuSize size = formatted ? 0 : (SuSize)x.Bits(73, 76);
            SuRgba mask = formatted ? (SuRgba)x.Bits(72, 76) : 0;
            (int handle, int cbufSlot) = bindless ? (0, TextureOperation.DefaultCbufSlot) : ATexHandle(context, x);
            int handleRegister = uniformHandle ? x.Bits(40, 46) : bindless ? x.Bits(64, 72) : 0;

            // The register-handle .P forms observed here use IGN addressing.
            if (bindless && (x.Bits(76, 96) != (load ? 0x1e0 : uniformHandle ? 0x8100 : 0x100) || mask == 0))
            {
                throw AFail(context, "formatted surface register-handle mode");
            }

            if (load)
            {
                EmitSuld(context, CacheOpLd.Ca, dim, size, handle, mask, x.Ra, x.Rd, handleRegister, formatted, false, bindless, cbufSlot);
            }
            else
            {
                EmitSust(context, CacheOpSt.Wb, dim, size, handle, mask, x.Ra, x.Rb, handleRegister, formatted, false, bindless, cbufSlot, uniformHandle ? RegisterType.Uniform : RegisterType.Gpr);
            }
        }

        // SUATOM Rd, [Ra], Rb (0x593): an atomic on an image through a handle, laid out as SUST's (handle 40..59, dimension 61..64) and as ATOMG's (operation
        // 87..91, size 73..76, Pu 81..83). Donkey Kong Bananza's append compute shaders take a counter with it (SUATOM.ADD.U32 on a 1D image, the old value
        // shuffled to the warp) before their SUST. A user uniform buffer may also supply a handle for a typed image atomic. 0x394 takes the handle in a register
        // (64..72) and is otherwise the same: Unreal's append counters, in 11,842 of Stellar Blade's 13,011 compute shaders (its light grid adds and exchanges with it).
        public static void ASuatom(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            bool bindless = x.Opcode == 0x394;
            (int handle, int cbufSlot) = bindless ? (0, TextureOperation.DefaultCbufSlot) : ATexHandle(context, x);
            SuatomSize size = (SuatomSize)x.Bits(73, 76);

            if (cbufSlot != TextureOperation.DefaultCbufSlot &&
                (!context.TranslatorContext.Options.Flags.HasFlag(TranslationFlags.UniformImageHandles) ||
                 cbufSlot is < 3 or > 16 || size is not (SuatomSize.U32 or SuatomSize.S32)))
            {
                throw AFail(context, $"SUATOM handle in bank {cbufSlot}");
            }

            if (x.Bits(81, 84) != 7)
            {
                throw AFail(context, "SUATOM with a predicate result");
            }

            EmitSuatom(context, (SuDim)x.Bits(61, 64), 0, (SuatomOp)x.Bits(87, 91), size, handle, x.Ra, x.Rb, bindless ? x.Rc : 0, x.Rd, false,
                isBindless: bindless, compareAndSwap: false, cbufSlot: cbufSlot);
        }

        // SURED.D.2D.ADD.STRONG.GPU.IGN U32 (0x59f): a reduction into an image, at the descriptor bits 54..59 (bank) and 40..54 (word offset) name as a
        // texture's, with the coordinates at 24..32 and the value at 32..40; dimension 61..64, size 73..76 (U32 at 0), operation 87..91 (ADD at 0).
        // Maxwell's SURED is the same operation over the same three sources (EmitSured), where the reduction itself lives. 0x3a0 is to 0x59f as 0x394 to 0x593.
        public static void ASured(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            bool bindless = x.Opcode == 0x3a0;
            (int handle, int cbufSlot) = bindless ? (0, TextureOperation.DefaultCbufSlot) : ATexHandle(context, x);
            SuatomSize size = (SuatomSize)x.Bits(73, 76);

            if (cbufSlot != TextureOperation.DefaultCbufSlot &&
                (!context.TranslatorContext.Options.Flags.HasFlag(TranslationFlags.UniformImageHandles) ||
                 cbufSlot is < 3 or > 16 || size is not (SuatomSize.U32 or SuatomSize.S32)))
            {
                throw AFail(context, $"SURED handle in bank {cbufSlot}");
            }

            EmitSured(context, (SuDim)x.Bits(61, 64), Clamp.Ign, (RedOp)x.Bits(87, 91), size, handle,
                x.Bits(24, 32), x.Bits(32, 40), bindless ? x.Rc : 0, byteAddress: false, isBindless: bindless, cbufSlot: cbufSlot);
        }

        // ISBERD / ISBEWR (0x923 / 0x927): a task or mesh program's stage buffer. NVN2 draws some geometry with task and mesh programs: while
        // SET_MESH_CONTROL is on, the task program sits in the vertex slot and the mesh program in the tessellation slot (header type VS), and each
        // writes its vertices' outputs as linear bytes into that buffer (Eglantine's NX2_NOTES rows 89 and 97; Mario Kart World's 24 LOD libraries do).
        // Workgroup-local input, attribute and primitive-map arrays retain this
        // layout until the Metal object/mesh wrappers publish the stage outputs.
        public static void AIsbe(EmitterContext context)
        {
            int[] layout = context.TranslatorContext.GpuAccessor.QueryAmpereStageBuffers();
            if (layout == null) throw AFail(context, "task/mesh program (ISBERD/ISBEWR): no task or mesh pipeline in this host");
            AmpereOp x = new(context.CurrOp);
            bool write = x.Opcode == 0x927;
            int region = x.Bits(76, 78);
            bool word = x.Bit(75);
            if (x.Bit(79) != write || (region != 0 && region != 3) || (!write && (region != 3 || !word)))
                throw AFail(context, "NVN2 stage-buffer access mode");

            Operand address = context.IAdd(GetSrcReg(context, x.Ra), Const(x.Bits(40, 64)));
            Operand index = context.ShiftRightU32(address, Const(2));
            if (!write)
            {
                Operand group = context.Load(StorageKind.Input, IoVariable.CtaId, null, Const(0));
                Operand value = layout[0] == 6 ? group : context.ConditionalSelect(context.ICompareEqual(address, Const(0)), group,
                    context.Load(StorageKind.SharedMemory, context.ResourceManager.AmpereInputMemoryId, index));
                context.Copy(Register(x.Rd, RegisterType.Gpr), value);
            }
            else if (region == 3)
            {
                if (!word) throw AFail(context, "NVN2 byte attribute write");
                context.Store(StorageKind.SharedMemory, context.ResourceManager.AmpereAttributeMemoryId, index, GetSrcReg(context, x.Rb));
            }
            else
            {
                if (layout[0] != 7 || (word && (x.Ra != RegisterConsts.RegisterZeroIndex || x.Bits(40, 64) != 3)))
                    throw AFail(context, "NVN2 primitive map write");
                // The map's reverse 32-bit count write at byte 3 is its first word.
                // U8 indices each get a word, avoiding races between neighboring byte writes.
                Operand value = GetSrcReg(context, x.Rb);
                context.Store(StorageKind.SharedMemory, context.ResourceManager.AmpereMapMemoryId, word ? Const(0) : address,
                    word ? value : context.BitwiseAnd(value, Const(255)));
            }
        }

        // BAR.SYNC: the workgroup barrier
        public static void ABar(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);

            if (x.Bits(77, 80) != 0 && x.Bits(77, 80) != 4)
            {
                throw AFail(context, $"BAR mode {x.Bits(77, 80)}");
            }

            context.Barrier();
        }

        // ---- textures ----

        // Texture dimension (61..64) → Maxwell's TexDim
        private static TexDim ATexDim(EmitterContext context, int dim)
        {
            return dim switch
            {
                0 => TexDim._1d,
                4 => TexDim.Array1d,
                1 => TexDim._2d,
                5 => TexDim.Array2d,
                2 => TexDim._3d,
                3 => TexDim.Cube,
                7 => TexDim.ArrayCube,
                _ => throw AFail(context, $"texture dimension {dim}"),
            };
        }

        // The constant buffer word that holds the texture handle (40..59: word offset 0..14, bank 14..19). NVN keeps the handle table in c[2]
        // (0x20 + 8 slot), the texture buffer Ryujinx assumes; NVN2 compute's handles in c[0] are mapped there (AMapC0); a handle in another bank is passed
        // with its bank.
        private static (int Handle, int CbufSlot) ATexHandle(EmitterContext context, AmpereOp x)
        {
            (int bank, int offset) = AMapC0(context, x.Bits(54, 59), x.Bits(40, 54) * 4);

            return (offset >> 2, bank == 2 ? TextureOperation.DefaultCbufSlot : bank);
        }

        // The two source blocks of a texture instruction from Ra and Rb (n0 and n1 registers). With .SCR (60) the whole sequence was spread over the two
        // registers instead (4 → 2 + 2, 3 → 2 + 1, 2 → 1 + 1; NAK try_scalarize_tex).
        private static (List<Operand> A, List<Operand> B) ATexBlocks(EmitterContext context, AmpereOp x, int n0, int n1)
        {
            List<Operand> seq = [];

            void Take(int reg, int n)
            {
                for (int k = 0; k < n; k++)
                {
                    seq.Add(reg + k >= RegisterConsts.RegisterZeroIndex ? Const(0) : context.Copy(Register(reg + k, RegisterType.Gpr)));
                }
            }

            if (x.Bit(60))
            {
                int total = n0 + n1;

                if (total > 4)
                {
                    throw AFail(context, "texture .SCR with more than four sources");
                }

                int k0 = total >= 3 ? 2 : 1;

                Take(x.Ra, System.Math.Min(k0, total));
                Take(x.Rb, total - System.Math.Min(k0, total));
            }
            else
            {
                Take(x.Ra, n0);
                Take(x.Rb, n1);
            }

            return (seq.GetRange(0, n0), seq.GetRange(n0, seq.Count - n0));
        }

        // The results (mask 72..76) of a texture instruction to their registers: in order to Rd, Rd + 1, ...; with a second destination (64..72) the first
        // two to Rd and the others to it. .F16 (79): two results a register, packed as halves (the first two to Rd, the others to the second destination or
        // Rd + 1).
        private static void ATexResults(EmitterContext context, AmpereOp x, Operand[] results, bool f16)
        {
            int d0 = x.Rd;
            int d1 = x.Rc;
            bool split = d1 != RegisterConsts.RegisterZeroIndex;

            void Write(int reg, Operand value)
            {
                if (reg < RegisterConsts.RegisterZeroIndex)
                {
                    context.Copy(Register(reg, RegisterType.Gpr), value);
                }
            }

            if (d0 == RegisterConsts.RegisterZeroIndex)
            {
                return;
            }

            if (f16)
            {
                for (int pair = 0; pair * 2 < results.Length; pair++)
                {
                    Operand lo = results[pair * 2];
                    Operand hi = pair * 2 + 1 < results.Length ? results[pair * 2 + 1] : ConstF(0);
                    Write(pair == 0 ? d0 : split ? d1 : d0 + 1, context.PackHalf2x16(lo, hi));
                }

                return;
            }

            for (int i = 0; i < results.Length; i++)
            {
                Write(!split || i < 2 ? d0 + i : d1 + i - 2, results[i]);
            }
        }

        // TEX, TLD, TLD4, TMML, TXD. Source blocks (NAK nak_nir_lower_tex, SM70): A = array index, coordinates (TXD: coordinates, then the array index
        // with the offsets in its high half); B = LOD / bias, offset, depth reference, sample (TXD: the derivatives, x and y interleaved). The results are
        // read into locals, then written in Ampere's layout.
        public static void ATex(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            int opcode = x.Opcode;

            // Register-backed texture stages use the bindless handle path.
            // Uniform forms put the handle in bits 40..46. TEX.B, TLD4.B and TLD.B
            // put it at the start of the second source block, TXD.B of the first.
            Operand boundHandle = null;
            bool handleInA = opcode == 0x36d;
            bool handleInB = opcode is 0x361 or 0x364 or 0x367;
            bool uniformHandle = opcode is 0xf60 or 0xf63 or 0xf66 or 0xf69 or 0xf6c;
            bool bindless = handleInA || handleInB || uniformHandle;

            if (uniformHandle)
            {
                int ur = x.Bits(40, 46);

                boundHandle = ur == RegisterConsts.UniformZeroIndex ? Const(0) : context.Copy(Register(ur, RegisterType.Uniform));
                opcode -= 0x400;
            }

            if (handleInB)
            {
                opcode += 0x7ff; // 0x361 to 0xb60, 0x364 to 0xb63, 0x367 to 0xb66
            }
            else if (handleInA)
            {
                opcode = 0xb6c;
            }

            TexDim dim = ATexDim(context, x.Bits(61, 64));
            SamplerType type = ConvertSamplerType(dim);
            bool isArray = type.HasFlag(SamplerType.Array);
            int coords = type.Dimensions;
            int mask = x.Bits(72, 76);
            bool f16 = x.Bit(79) && opcode != 0xb6c;

            if (x.Bits(81, 84) != RegisterConsts.PredicateTrueIndex && opcode != 0xb69)
            {
                throw AFail(context, "texture residency predicate");
            }

            TextureFlags flags = TextureFlags.None;
            int lod = 0;
            bool offset = false, depth = false, ms = false, ptp = false;
            int n1 = 0;

            switch (opcode)
            {
                case 0xb60: // TEX: lod 87..90 (0 auto, 1 zero, 2 bias, 3 level), AOFFI 76, depth reference 78
                    lod = x.Bits(87, 90);
                    offset = x.Bit(76);
                    depth = x.Bit(78);
                    if (lod > 3)
                    {
                        throw AFail(context, $"TEX lod mode {lod}");
                    }

                    n1 = (lod >= 2 ? 1 : 0) + (offset ? 1 : 0) + (depth ? 1 : 0);
                    break;
                case 0xb66: // TLD: lod 87..90 (1 zero, 3 level), AOFFI 76, multisample 78
                    lod = x.Bits(87, 90);
                    offset = x.Bit(76);
                    ms = x.Bit(78);
                    if (lod is not 1 and not 3)
                    {
                        throw AFail(context, $"TLD lod mode {lod}");
                    }

                    flags |= TextureFlags.IntCoords;
                    n1 = (lod == 3 ? 1 : 0) + (offset ? 1 : 0) + (ms ? 1 : 0);
                    break;
                case 0xb63: // TLD4: offset mode 76..78 (1 AOFFI, 2 per texel), depth reference 78, component 87..89
                    int offMode = x.Bits(76, 78);
                    depth = x.Bit(78);
                    if (offMode == 3)
                    {
                        throw AFail(context, "TLD4 offset mode 3");
                    }

                    offset = offMode != 0;
                    ptp = offMode == 2;
                    flags |= TextureFlags.Gather;
                    n1 = (offMode == 2 ? 2 : offMode) + (depth ? 1 : 0);
                    break;
                case 0xb6c: // TXD: AOFFI 76
                    offset = x.Bit(76);
                    flags |= TextureFlags.Derivatives;
                    break;
            }

            (int handle, int cbufSlot) = bindless ? (0, TextureOperation.DefaultCbufSlot) : ATexHandle(context, x);
            List<Operand> sources = [];
            Operand arrayIndex = null;

            if (bindless)
            {
                flags |= TextureFlags.Bindless;
            }

            if (opcode == 0xb6c)
            {
                int firstCoord = handleInA ? 1 : 0;
                int packedIndex = firstCoord + coords;
                int n0 = packedIndex + (isArray || offset ? 1 : 0);
                (List<Operand> a, List<Operand> derivatives) = ATexBlocks(context, x, n0, 2 * coords);

                if (bindless)
                {
                    sources.Add(handleInA ? a[0] : boundHandle);
                }
                sources.AddRange(a.GetRange(firstCoord, coords));

                if (isArray)
                {
                    sources.Add(context.BitwiseAnd(a[packedIndex], Const(0xffff)));
                }

                sources.AddRange(derivatives);

                if (offset)
                {
                    for (int i = 0; i < coords; i++)
                    {
                        sources.Add(context.BitfieldExtractS32(a[packedIndex], Const(16 + i * 4), Const(4)));
                    }

                    flags |= TextureFlags.Offset;
                }
            }
            else
            {
                int n0 = coords + (isArray ? 1 : 0);
                (List<Operand> a, List<Operand> b) = ATexBlocks(context, x, n0, n1 + (handleInB ? 1 : 0));
                int ia = 0, ib = 0;

                if (handleInB)
                {
                    boundHandle = b[ib++];
                }

                if (bindless)
                {
                    sources.Add(boundHandle);
                }

                if (isArray)
                {
                    arrayIndex = a[ia++];
                }

                for (int i = 0; i < coords; i++)
                {
                    sources.Add(a[ia++]);
                }

                if (isArray)
                {
                    sources.Add(arrayIndex);
                }

                Operand lodValue = null;

                if ((opcode == 0xb60 && lod >= 2) || (opcode == 0xb66 && lod == 3))
                {
                    lodValue = b[ib++];
                }

                Operand off0 = offset ? b[ib++] : null;
                Operand off1 = ptp ? b[ib++] : null;

                if (depth)
                {
                    sources.Add(b[ib++]);
                    type |= SamplerType.Shadow;
                }

                if (opcode == 0xb60 || opcode == 0xb66)
                {
                    if (!ms && (lod == 1 || lod == 3))
                    {
                        sources.Add(lodValue ?? (opcode == 0xb66 ? Const(0) : ConstF(0)));
                        flags |= TextureFlags.LodLevel;
                    }
                }

                if (offset && opcode != 0xb63)
                {
                    for (int i = 0; i < coords; i++)
                    {
                        sources.Add(context.BitfieldExtractS32(off0, Const(i * 4), Const(4)));
                    }

                    flags |= TextureFlags.Offset;
                }
                else if (offset)
                {
                    int texels = ptp ? 4 : 1;

                    for (int i = 0; i < coords * texels; i++)
                    {
                        Operand packed = (i >> 2 & 1) == 0 ? off0 : off1;
                        sources.Add(context.BitfieldExtractS32(packed, Const((i & 3) * 8), Const(6)));
                    }

                    flags |= ptp ? TextureFlags.Offsets : TextureFlags.Offset;
                }

                if (opcode == 0xb60 && lod == 2)
                {
                    sources.Add(lodValue);
                    flags |= TextureFlags.LodBias;
                }

                if (ms)
                {
                    sources.Add(b[ib++]);
                    type |= SamplerType.Multisample;
                }

                if (opcode == 0xb63 && !depth)
                {
                    sources.Add(Const(x.Bits(87, 89)));
                }

                if (opcode == 0xb66 && type == SamplerType.Texture1D && lod == 1 && !offset)
                {
                    // A register handle has no slot to ask about; NVN2 compute's handle tables hold texel buffers here (Unreal's Buffer<> reads)
                    IGpuAccessor gpu = context.TranslatorContext.GpuAccessor;

                    // and so do the handles a graphics shader names in its game's uniform buffer: Unreal's vertex fetch reads every mesh's normals and texture coordinates there
                    if (bindless ? gpu.QueryUboHandles() : cbufSlot != TextureOperation.DefaultCbufSlot && gpu.QueryUboTexelBuffers() || gpu.QuerySamplerType(handle) == SamplerType.TextureBuffer)
                    {
                        type = SamplerType.TextureBuffer;
                        sources.RemoveAt(sources.Count - 1);
                        flags &= ~TextureFlags.LodLevel;
                    }
                }
            }

            int count = BitOperations.PopCount((uint)mask);
            Operand[] results = new Operand[count];

            for (int i = 0; i < count; i++)
            {
                results[i] = Local();
            }

            if (opcode == 0xb69)
            {
                ATmml(context, type, flags, handle, cbufSlot, mask, results, sources.ToArray());
            }
            else
            {
                SetBindingPair setAndBinding = bindless ? default : context.ResourceManager.GetTextureOrImageBinding(
                    Instruction.TextureSample,
                    type,
                    TextureFormat.Unknown,
                    flags,
                    cbufSlot,
                    handle);

                context.TextureSample(type, flags, setAndBinding, mask, results, sources.ToArray());
            }

            ATexResults(context, x, results, f16);
        }

        // TMML: the LOD a sample would use, x and y in 8.8 fixed point (as Maxwell's)
        private static void ATmml(EmitterContext context, SamplerType type, TextureFlags flags, int handle, int cbufSlot, int mask, Operand[] results, Operand[] sources)
        {
            SetBindingPair setAndBinding = flags.HasFlag(TextureFlags.Bindless) ? default : context.ResourceManager.GetTextureOrImageBinding(
                Instruction.Lod, type, TextureFormat.Unknown, flags, cbufSlot, handle);
            int r = 0;

            for (int comp = 0; comp < 4; comp++)
            {
                if ((mask & (1 << comp)) == 0)
                {
                    continue;
                }

                if (comp >= 2)
                {
                    context.Copy(results[r++], Const(0));
                    continue;
                }

                Operand res = context.Lod(type, flags, setAndBinding, comp ^ 1, sources);
                context.Copy(results[r++], context.FP32ConvertToS32(context.FPMultiply(res, ConstF(256.0f))));
            }
        }

        // TXQ Rd, Ra: query 62..64 (dimensions with Ra the LOD, texture type); results as the other texture instructions
        public static void ATxq(EmitterContext context)
        {
            AmpereOp x = new(context.CurrOp);
            int query = x.Bits(62, 64);
            int mask = x.Bits(72, 76);
            // 0x370 is to 0xb6f as 0x361 to 0xb60: the handle in a register, Ra, with the LOD after it (Fire Emblem Fortune's Weave's lighting: MOV R1c, R64; MOV R1d, RZ; TXQ R1d, R1c). The shape
            // has no field here and width and height do not depend on it, so 2D, as Maxwell's bindless TXQ. A third size is a volume's depth: as 2D it read 0, and the patch of
            // Unreal's lightmap indirection texture (Stellar Blade's 0b951b24d840eed2, the one such query of its 13,011 compute shaders) found every texel out of bounds
            // shortcut: a 2D array's layer count looks the same, take the shape from the handle's other uses when a shader asks for one
            bool uniformHandle = x.Opcode == 0xf6f;
            bool bindless = uniformHandle || x.Opcode == 0x370;
            (int handle, int cbufSlot) = bindless ? (0, TextureOperation.DefaultCbufSlot) : ATexHandle(context, x);
            SamplerType type = bindless ? (query == 0 && (mask & 4) != 0 ? SamplerType.Texture3D : SamplerType.Texture2D) : context.TranslatorContext.GpuAccessor.QuerySamplerType(handle);
            TextureFlags flags = bindless ? TextureFlags.Bindless : TextureFlags.None;

            int count = BitOperations.PopCount((uint)mask);
            Operand[] results = new Operand[count];

            for (int i = 0; i < count; i++)
            {
                results[i] = Local();
            }

            Operand Src(int reg) => reg >= RegisterConsts.RegisterZeroIndex ? Const(0) : context.Copy(Register(reg, RegisterType.Gpr));

            Operand[] sources = x.Opcode switch
            {
                0xf6f => [context.Copy(Register(x.Bits(40, 46), RegisterType.Uniform)), Src(x.Ra)],
                0x370 => [Src(x.Ra), Src(x.Ra + 1)],
                _ => [Src(x.Ra)],
            };

            if (query == 0)
            {
                SetBindingPair setAndBinding = bindless ? default : context.ResourceManager.GetTextureOrImageBinding(
                    Instruction.TextureQuerySize, type, TextureFormat.Unknown, TextureFlags.None, cbufSlot, handle);
                int r = 0;

                for (int comp = 0; comp < 4; comp++)
                {
                    if ((mask & (1 << comp)) != 0)
                    {
                        context.Copy(results[r++], context.TextureQuerySize(type, flags, setAndBinding, comp, sources));
                    }
                }
            }
            else if (query == 1)
            {
                SetBindingPair setAndBinding = bindless ? default : context.ResourceManager.GetTextureOrImageBinding(
                    Instruction.TextureQuerySamples, type, TextureFormat.Unknown, TextureFlags.None, cbufSlot, handle);
                int r = 0;

                for (int comp = 0; comp < 4; comp++)
                {
                    if ((mask & (1 << comp)) != 0)
                    {
                        context.Copy(results[r++], comp == 2 ? context.TextureQuerySamples(type, flags, setAndBinding, sources) : Const(0));
                    }
                }
            }
            else
            {
                throw AFail(context, $"TXQ query {query}");
            }

            ATexResults(context, x, results, false);
        }
    }
}

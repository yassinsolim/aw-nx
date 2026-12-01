// aw-nx (2026-12-01, aw_gpu_skin): Advanced Warfare's skinned vertices written by the GPU. The game skins every
// character on the CPU (sub_825BB460's four kernels, one to four bones a vertex) into a 24-byte guest vertex that the
// renderer then converts to host floats; with the key, a kernel call is kept as a group (cpu/aw_gpu_skin.cpp) and the
// first draw of a frame that binds such vertices has every group of that frame's buffer written here, straight into
// the host vertex layout (render/draw.cpp AwGpuSkinStreamsLocked). One thread a vertex; a group starts on a
// 64-thread boundary and the map names each 64 threads' group.
//   set 0 : RWByteAddressBuffer[3] (u0, space0): the frame's data (groups, map, bones, decode tables), the models'
//           vertices and blend records (guest bytes, big-endian), the host vertices
//   push  : AwSkinPush (b0, space1)
// Must match BuildAwSkinPipeline in video.cpp and AwSkinPush / AwSkinGroup in video.h.
// The kernels are aw_skin_kernels.hlsli (tools/aw_skin_soa.py writes it from the game's own statements).

struct AwSkinPush
{
    uint groups;       // bytes, in the frame's data: 16 words a group
    uint map;          // bytes, in the frame's data: a group index for every 64 threads
    uint threads;      // 64 * the map's entries
    uint destOffset;   // bytes, in the host vertices: the batch's base
    uint hostStride;   // bytes: 16 * (1 + the packed elements)
    uint packed0;      // 0, or 1 + the guest word (4 or 5) the element at host offset 16 decodes
    uint packed1;      // the same for host offset 32
    uint decode;       // bytes, in the frame's data: for each packed element 1024 floats, then 4 for the two-bit field
    uint4 ta;          // the game's table at 0x843A35A0 (lanes 0 to 3)
    uint4 tb;          // the game's table at 0x843A3A40
};

#ifdef __spirv__
[[vk::push_constant]] ConstantBuffer<AwSkinPush> g_Push;
#else
ConstantBuffer<AwSkinPush> g_Push : register(b0, space1);
#endif

RWByteAddressBuffer g_Buffers[3] : register(u0, space0);

uint Swap(uint value)
{
    return (value << 24) | ((value << 8) & 0x00FF0000u) | ((value >> 8) & 0x0000FF00u) | (value >> 24);
}

struct AwSkinIn
{
    uint sv0, sv1;             // the vertex's words 3 and 2 (its two packed normals)
    uint sh0, sh1, sh2, sh3;   // its four shorts, sign extended: the fourth, third, second, first
    uint sc0, sc1, sc2, sc3;   // the surface's scale
    uint ta0, ta1, ta2, ta3;
    uint tb0, tb1, tb2, tb3;
    uint blend;                // bytes, in the models' buffer: the vertex's blend record
    uint bones;                // the guest address of the bones
    uint boneBias;             // what turns a bone's guest address into its place in the frame's data
};

struct AwSkinOut
{
    uint x, y, z, w, p0, p1;
};

// A big-endian 16-bit field of a blend record (at an even address).
uint AwBlend16(uint address)
{
    const uint word = g_Buffers[1].Load(address & ~3u) >> ((address & 2u) * 8u);
    return ((word & 0xFFu) << 8) | ((word >> 8) & 0xFFu);
}

uint AwWeight(AwSkinIn i, uint k)
{
    return AwBlend16(i.blend + k);
}

// lvx at a bone's row: the 16 bytes at the address rounded down, lane 0 their last word.
uint AwBone(AwSkinIn i, uint k, uint shift, uint row, uint lane)
{
    const uint address = ((i.bones + (AwBlend16(i.blend + k) >> shift) + row) & ~15u) + 4u * (3u - lane);
    return Swap(g_Buffers[0].Load(address + i.boneBias));
}


#define AW_PRECISE precise
// The game's vmaddfp is fused, and so is the Switch build's (REX_VMX_FUSED_MADD); the PC build's kernels round the
// product first. The unpacking of a normal (3.0 + field / 2^22, times 8200, minus 24624) keeps its digits only when
// fused, so each build's pass rounds as that build's CPU does: its vertices then compare with the CPU's.
#ifdef BANJO_DEKO3D
#define AW_MAD(a, b, c) mad(a, b, c)
#else
float AwMadSplit(float a, float b, float c)
{
    precise float product = a * b;
    precise float sum = product + c;
    return sum;
}
#define AW_MAD(a, b, c) AwMadSplit(a, b, c)
#endif
#include "aw_skin_ops.hlsli"
#include "aw_skin_kernels.hlsli"

uint SignExtend16(uint value)
{
    return uint(int(value << 16) >> 16);
}

void StorePacked(uint dst, uint word, uint table)
{
    const uint4 decoded = uint4(g_Buffers[0].Load(table + (word & 0x3FFu) * 4u),
                                g_Buffers[0].Load(table + ((word >> 10) & 0x3FFu) * 4u),
                                g_Buffers[0].Load(table + ((word >> 20) & 0x3FFu) * 4u),
                                g_Buffers[0].Load(table + 4096u + (word >> 30) * 4u));
    g_Buffers[2].Store4(dst, decoded);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_Push.threads)
        return;
    const uint workgroup = id.x >> 6;
    const uint group = g_Push.groups + g_Buffers[0].Load(g_Push.map + workgroup * 4u) * 64u;
    const uint4 head = g_Buffers[0].Load4(group);       // kind and stride, count, source, blend
    const uint4 place = g_Buffers[0].Load4(group + 16); // bones, bone bias, dest, first workgroup
    const uint vertex = ((workgroup - place.w) << 6) + (id.x & 63u);
    if (vertex >= head.y)
        return;
    const uint kind = head.x & 0xFFu;
    const uint4 scale = g_Buffers[0].Load4(group + 32);
    const uint4 source = g_Buffers[1].Load4(head.z + vertex * (head.x >> 8));
    const uint word0 = Swap(source.x), word1 = Swap(source.y);

    AwSkinIn i;
    i.sv0 = Swap(source.w);
    i.sv1 = Swap(source.z);
    i.sh0 = SignExtend16(word1);
    i.sh1 = SignExtend16(word1 >> 16);
    i.sh2 = SignExtend16(word0);
    i.sh3 = SignExtend16(word0 >> 16);
    i.sc0 = Swap(scale.w);
    i.sc1 = Swap(scale.z);
    i.sc2 = Swap(scale.y);
    i.sc3 = Swap(scale.x);
    i.ta0 = g_Push.ta.x; i.ta1 = g_Push.ta.y; i.ta2 = g_Push.ta.z; i.ta3 = g_Push.ta.w;
    i.tb0 = g_Push.tb.x; i.tb1 = g_Push.tb.y; i.tb2 = g_Push.tb.z; i.tb3 = g_Push.tb.w;
    i.blend = head.w + vertex * (2u + 4u * kind);
    i.bones = place.x;
    i.boneBias = place.y;

    AwSkinOut o;
    [branch] switch (kind)
    {
    case 0: o = AwSkin1(i); break;
    case 1: o = AwSkin2(i); break;
    case 2: o = AwSkin3(i); break;
    default: o = AwSkin4(i); break;
    }

    const uint dst = g_Push.destOffset + place.z + vertex * g_Push.hostStride;
    g_Buffers[2].Store4(dst, uint4(o.x, o.y, o.z, o.w));
    [branch] if (g_Push.packed0 != 0)
        StorePacked(dst + 16, g_Push.packed0 == 5 ? o.p0 : o.p1, g_Push.decode);
    [branch] if (g_Push.packed1 != 0)
        StorePacked(dst + 32, g_Push.packed1 == 5 ? o.p0 : o.p1, g_Push.decode + 4112u);
}

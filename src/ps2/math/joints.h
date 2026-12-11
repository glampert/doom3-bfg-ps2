// ================================================================================================
// File: joints.h
// Brief: id's md5 joint arithmetic in VU0 macro mode (docs/plans/ENTITY_RENDERING.md, E4): joint
//        quaternions to joint matrices (idSIMDProcessor::ConvertJointQuatsToJointMats) and the parent
//        chain (TransformJoints), which posing an md5 entity spends over half its EE time in. Each
//        follows id's scalar code operation for operation: the same products in the same order, so only
//        the VU's rounding of a sum can differ from the FPU's. id's SIMD processor on the PS2 calls
//        them (Simd.cpp, under PS2_D3BFG_VU0_JOINTS).
//
//        Layouts are id's: an idJointQuat is 8 floats (q x, y, z, w, then t x, y, z, and a pad), an
//        idJointMat 12 (three rows: a rotation row then its translation). Both arrays must be 16-byte
//        aligned: every quaternion, translation and row is then one lqc2/sqc2.
//
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"

namespace ps2::math
{

static constexpr int kJointQuatFloats = 8;
static constexpr int kJointMatFloats = 12;

// The joint matrices of 'count' joint quaternions: each row of the transposed idQuat::ToMat3, with the
// translation in its w.
//   row 0 = (1 - (yy + zz), xy + wz, xz - wy, tx)
//   row 1 = (xy - wz, 1 - (xx + zz), yz + wx, ty)
//   row 2 = (xz + wy, yz - wx, 1 - (xx + yy), tz)
// with xx = x * x2, xy = x * y2 and so on as id names them (q * q2.x gives xx, xy, xz and wx in its
// lanes; doubling is exact, so y * x2 is x * y2 to the bit).
inline void ConvertJointQuatsToJointMats(float * mats, const float * quats, int count)
{
    for (int joint = 0; joint < count; ++joint)
    {
        asm volatile(
            "lqc2      $vf1, 0x00(%1)        \n\t" // vf1 = q (x, y, z, w)
            "lqc2      $vf2, 0x10(%1)        \n\t" // vf2 = t
            "vadd      $vf3, $vf1, $vf1      \n\t" // vf3 = (x2, y2, z2, w2)
            "vmulx     $vf4, $vf1, $vf3      \n\t" // vf4 = (xx, xy, xz, wx)
            "vmuly     $vf5, $vf1, $vf3      \n\t" // vf5 = (xy, yy, yz, wy)
            "vmulz     $vf6, $vf1, $vf3      \n\t" // vf6 = (xz, yz, zz, wz)
            "vmul      $vf7, $vf1, $vf3      \n\t" // vf7 = (xx, yy, zz, ww)
            "vmr32     $vf8, $vf7            \n\t" // vf8 = (yy, zz, ww, xx)
            "vmr32     $vf9, $vf8            \n\t" // vf9 = (zz, ww, xx, yy)
            "vaddz.x   $vf10, $vf8, $vf7     \n\t" // vf10.x = yy + zz
            "vaddx.y   $vf10, $vf8, $vf7     \n\t" // vf10.y = zz + xx
            "vaddy.z   $vf10, $vf9, $vf7     \n\t" // vf10.z = xx + yy
            "vaddw.xyz $vf11, $vf0, $vf0     \n\t" // vf11 = (1, 1, 1)
            "vsub.xyz  $vf10, $vf11, $vf10   \n\t" // vf10 = the diagonal
            "vaddw.y   $vf12, $vf4, $vf6     \n\t" // row 0: xy + wz
            "vsubw.z   $vf12, $vf4, $vf5     \n\t" //        xz - wy
            "vmove.x   $vf12, $vf10          \n\t" //        1 - (yy + zz)
            "vmulx.w   $vf12, $vf0, $vf2     \n\t" //        tx
            "vsubw.x   $vf13, $vf5, $vf6     \n\t" // row 1: xy - wz
            "vaddw.z   $vf13, $vf5, $vf4     \n\t" //        yz + wx
            "vmove.y   $vf13, $vf10          \n\t" //        1 - (xx + zz)
            "vmuly.w   $vf13, $vf0, $vf2     \n\t" //        ty
            "vaddw.x   $vf14, $vf6, $vf5     \n\t" // row 2: xz + wy
            "vsubw.y   $vf14, $vf6, $vf4     \n\t" //        yz - wx
            "vmove.z   $vf14, $vf10          \n\t" //        1 - (xx + yy)
            "vmulz.w   $vf14, $vf0, $vf2     \n\t" //        tz
            "sqc2      $vf12, 0x00(%0)       \n\t"
            "sqc2      $vf13, 0x10(%0)       \n\t"
            "sqc2      $vf14, 0x20(%0)       \n\t"
            :
            : "r"(mats + kJointMatFloats * joint), "r"(quats + kJointQuatFloats * joint)
            : "memory");
    }
}

// Joints 'first' to 'last' made model space in order, each multiplied by its parent's (already done,
// 'parents[i]' below i): idJointMat::operator*=, whose row r is the parent's row r weighting this joint's
// rows, plus the parent's translation (row r = p[r].x * row0 + p[r].y * row1 + p[r].z * row2 + (0, 0, 0,
// p[r].w)).
inline void TransformJoints(float * mats, const int * parents, int first, int last)
{
    for (int joint = first; joint <= last; ++joint)
    {
        asm volatile(
            "lqc2      $vf1, 0x00(%0)        \n\t" // vf1-vf3 = this joint's rows
            "lqc2      $vf2, 0x10(%0)        \n\t"
            "lqc2      $vf3, 0x20(%0)        \n\t"
            "lqc2      $vf4, 0x00(%1)        \n\t" // vf4-vf6 = the parent's rows
            "lqc2      $vf5, 0x10(%1)        \n\t"
            "lqc2      $vf6, 0x20(%1)        \n\t"
            "vmulax    $ACC, $vf1, $vf4      \n\t" // row 0
            "vmadday   $ACC, $vf2, $vf4      \n\t"
            "vmaddaz   $ACC, $vf3, $vf4      \n\t"
            "vmaddw    $vf7, $vf0, $vf4      \n\t"
            "vmulax    $ACC, $vf1, $vf5      \n\t" // row 1
            "vmadday   $ACC, $vf2, $vf5      \n\t"
            "vmaddaz   $ACC, $vf3, $vf5      \n\t"
            "vmaddw    $vf8, $vf0, $vf5      \n\t"
            "vmulax    $ACC, $vf1, $vf6      \n\t" // row 2
            "vmadday   $ACC, $vf2, $vf6      \n\t"
            "vmaddaz   $ACC, $vf3, $vf6      \n\t"
            "vmaddw    $vf9, $vf0, $vf6      \n\t"
            "sqc2      $vf7, 0x00(%0)        \n\t"
            "sqc2      $vf8, 0x10(%0)        \n\t"
            "sqc2      $vf9, 0x20(%0)        \n\t"
            :
            : "r"(mats + kJointMatFloats * joint), "r"(mats + kJointMatFloats * parents[joint])
            : "memory");
    }
}

} // namespace ps2::math

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Apple SIMD subset used by the offline client. NDK Clang supports vector
// swizzles and the padded three-component layout on both ARM64 and x86-64.
#include <cmath>
#include <cstdint>
#include <type_traits>
namespace simd {
using float2 = float __attribute__((ext_vector_type(2)));
using float3 = float __attribute__((ext_vector_type(3)));
using float4 = float __attribute__((ext_vector_type(4)));
using double3 = double __attribute__((ext_vector_type(3)));
using uint2 = unsigned __attribute__((ext_vector_type(2)));
using uint4 = unsigned __attribute__((ext_vector_type(4)));
using uchar4 = unsigned char __attribute__((ext_vector_type(4)));
struct float3x3 { float3 columns[3]; };
struct float4x4 { float4 columns[4]; };
static_assert(sizeof(float3)==16 && sizeof(float4x4)==64);
inline float3 operator*(const float3x3& m,float3 v) {
    return m.columns[0]*v.x+m.columns[1]*v.y+m.columns[2]*v.z;
}
inline float4 operator*(const float4x4& m,float4 v) {
    return m.columns[0]*v.x+m.columns[1]*v.y+m.columns[2]*v.z+m.columns[3]*v.w;
}
inline float3x3 operator*(const float3x3& a,const float3x3& b) {
    return {a*b.columns[0],a*b.columns[1],a*b.columns[2]};
}
inline float4x4 operator*(const float4x4& a,const float4x4& b) {
    return {a*b.columns[0],a*b.columns[1],a*b.columns[2],a*b.columns[3]};
}
template<class M> inline M transpose(const M& a) {
    M b;
    constexpr int n=sizeof(a.columns)/sizeof(a.columns[0]);
    for(int i=0;i<n;i++)for(int j=0;j<n;j++)b.columns[i][j]=a.columns[j][i];
    return b;
}
inline float dot(float2 a,float2 b){return a.x*b.x+a.y*b.y;}
inline float dot(float3 a,float3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
inline float dot(float4 a,float4 b){return a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w;}
inline double dot(double3 a,double3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
template<class V> inline V cross(V a,V b){return a.yzx*b.zxy-a.zxy*b.yzx;}
template<class V> inline auto length_squared(V v){return dot(v,v);}
template<class V> inline auto length(V v){return std::sqrt(dot(v,v));}
template<class V> inline auto distance_squared(V a,V b){return length_squared(a-b);}
template<class V> inline auto distance(V a,V b){return length(a-b);}
template<class V> inline V normalize(V v){return v/length(v);}
template<class T,int N> using vec=T __attribute__((ext_vector_type(N)));
template<class T,int N> inline bool all(vec<T,N> v){for(int i=0;i<N;i++)if(!v[i])return false;return true;}
template<class T,int N> inline bool any(vec<T,N> v){for(int i=0;i<N;i++)if(v[i])return true;return false;}
template<class T,int N> inline vec<int,N> isfinite(vec<T,N> v){
    vec<int,N> m;for(int i=0;i<N;i++)m[i]=std::isfinite(v[i])?-1:0;return m;
}
template<class V> inline V min(V a,V b){return __builtin_elementwise_min(a,b);}
template<class V> inline V max(V a,V b){return __builtin_elementwise_max(a,b);}
inline float2 trunc(float2 a){return {std::trunc(a.x),std::trunc(a.y)};}
}
inline constexpr simd::float4x4 matrix_identity_float4x4={simd::float4{1,0,0,0},simd::float4{0,1,0,0},simd::float4{0,0,1,0},simd::float4{0,0,0,1}};
inline constexpr simd::float3x3 matrix_identity_float3x3={simd::float3{1,0,0},simd::float3{0,1,0},simd::float3{0,0,1}};
inline simd::float4 simd_make_float4(simd::float3 p,float w){return {p.x,p.y,p.z,w};}
inline simd::double3 simd_double(simd::float3 v){return __builtin_convertvector(v,simd::double3);}
inline simd::float3 simd_float(simd::double3 v){return __builtin_convertvector(v,simd::float3);}
template<class A,class B> inline auto simd_mul(A a,B b){return a*b;}
template<class V> inline V simd_abs(V v){return __builtin_elementwise_abs(v);}
template<class V> inline V simd_clamp(V v,V lo,V hi){return simd::min(hi,simd::max(v,lo));}
template<class V> inline bool simd_equal(V a,V b){return simd::all(a==b);}
inline bool simd_equal(const simd::float4x4& a,const simd::float4x4& b){
    for(int i=0;i<4;i++)if(simd::any(a.columns[i]!=b.columns[i]))return false;
    return true;
}
inline simd::float4 simd_quaternion(float a,simd::float3 axis){
    return simd_make_float4(axis*std::sin(.5f*a),std::cos(.5f*a));
}
inline simd::float3x3 simd_matrix3x3(simd::float4 q){
    using simd::float3;
    auto x=q.x,y=q.y,z=q.z,w=q.w;
    return {float3{1-2*(y*y+z*z),2*(x*y+z*w),2*(x*z-y*w)},
            float3{2*(x*y-z*w),1-2*(x*x+z*z),2*(y*z+x*w)},
            float3{2*(x*z+y*w),2*(y*z-x*w),1-2*(x*x+y*y)}};
}
#define simd_cross simd::cross
#define simd_dot simd::dot
#define simd_all simd::all
#define simd_any simd::any
#define simd_normalize simd::normalize
#define simd_transpose simd::transpose
#define simd_min simd::min
#define simd_max simd::max
#define simd_length simd::length
#define simd_length_squared simd::length_squared
#define simd_distance simd::distance
#define simd_distance_squared simd::distance_squared
// All simulation transforms passed to the inverse are affine (possibly scaled).
inline simd::float4x4 simd_inverse(const simd::float4x4& m){
    using namespace simd;
    const auto a=m.columns[0].xyz,b=m.columns[1].xyz,c=m.columns[2].xyz;
    const auto t=m.columns[3].xyz;
    const float det=dot(a,cross(b,c));
    float3x3 inv=transpose(float3x3{cross(b,c)/det,cross(c,a)/det,cross(a,b)/det});
    return {simd_make_float4(inv.columns[0],0),simd_make_float4(inv.columns[1],0),
            simd_make_float4(inv.columns[2],0),simd_make_float4(inv*(-t),1)};
}
inline simd::float4x4 simd_matrix4x4(simd::float4 q){
    auto m=simd_matrix3x3(q);
    auto result=matrix_identity_float4x4;
    for(int i=0;i<3;++i)result.columns[i].xyz=m.columns[i];
    return result;
}

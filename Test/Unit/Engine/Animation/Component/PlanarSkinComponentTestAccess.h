/**
 * @file PlanarSkinComponentTestAccess.h
 * @brief 테스트가 `PlanarSkinComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/VectorMath.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/PlanarSkinComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "PlanarSkinComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PlanarSkinComponentTestAccess @brief `PlanarSkinComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PlanarSkinComponentTestAccess
    {
        static constexpr const utf8* kMakeSkeleton = "makeSkeleton";
        static constexpr const utf8* kMakeMesh = "makeMesh";
        static constexpr const utf8* kMakeClip = "makeClip";
        static constexpr const utf8* kSampleSway = "sampleSway";

        static shared_ptr<Skeleton>      makeSkeleton( float32 height, uint32 boneCount ) { return test::ReflectedMethod<shared_ptr<Skeleton>( float32, uint32 )>::callStatic<PlanarSkinComponent>( kMakeSkeleton, height, boneCount ); }
        static shared_ptr<Mesh>          makeMesh( const float2& size, uint32 boneCount, uint32 segmentsPerBone ) { return test::ReflectedMethod<shared_ptr<Mesh>( const float2&, uint32, uint32 )>::callStatic<PlanarSkinComponent>( kMakeMesh, size, boneCount, segmentsPerBone ); }
        static shared_ptr<AnimationClip> makeClip( const Skeleton& skeleton, const vector<PlanarSkinKey>& listKey, Duration boneDelay ) { return test::ReflectedMethod<shared_ptr<AnimationClip>( const Skeleton&, const vector<PlanarSkinKey>&, Duration )>::callStatic<PlanarSkinComponent>( kMakeClip, skeleton, listKey, boneDelay ); }
        static float32                   sampleSway( const vector<PlanarSkinKey>& listKey, float32 time ) { return test::ReflectedMethod<float32( const vector<PlanarSkinKey>&, float32 )>::callStatic<PlanarSkinComponent>( kSampleSway, listKey, time ); }
    };
} // namespace sw

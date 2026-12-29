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

#if defined( SW_SHIPPING )
    #error "PlanarSkinComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PlanarSkinComponentTestAccess @brief `PlanarSkinComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PlanarSkinComponentTestAccess
    {
        static shared_ptr<Skeleton>      makeSkeleton( float32 height, uint32 boneCount ) { return PlanarSkinComponent::makeSkeleton( height, boneCount ); }
        static shared_ptr<Mesh>          makeMesh( const float2& size, uint32 boneCount, uint32 segmentsPerBone ) { return PlanarSkinComponent::makeMesh( size, boneCount, segmentsPerBone ); }
        static shared_ptr<AnimationClip> makeClip( const Skeleton& skeleton, const vector<PlanarSkinKey>& listKey, Duration boneDelay ) { return PlanarSkinComponent::makeClip( skeleton, listKey, boneDelay ); }
        static float32                   sampleSway( const vector<PlanarSkinKey>& listKey, float32 time ) { return PlanarSkinComponent::sampleSway( listKey, time ); }
    };
} // namespace sw

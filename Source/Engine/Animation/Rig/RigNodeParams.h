/**
 * @file RigNodeParams.h
 * @brief 리그 파일(`*.rig.xml`)의 원소마다 받는 칸입니다 — 에셋 루트 · 대상 · 노드 공통 키 · 노드 종류마다의 키와 그 목록 원소(`<item>`).
 * @details 칸의 초기값이 "적지 않음" 값이고, 필수 · 범위 · 비면 안 되는 목록은 PROPERTY 가 정본이다. 노드 구조체는 공통 키(`RigNodeCommonParams`)를 물려받아 원소 하나를 한 번에 읽는다(`RigNode::readParams`).
 *          파일 키는 밑줄 이름이라 칸마다 `Name` 을 적는다.
 *          도 단위로 적는 스칼라 각은 `Radians` 칸이라 읽는 입구가 라디안으로 담는다(파일 글은 도). 오일러 각은 `EulerAngles` 칸이고 노드가 쿼터니언으로 옮긴다.
 *          언리얼 애님 노드의 UPROPERTY 파라미터 구조체 자리다 — 키 · 기본값 · 범위를 한 곳에 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Rig/RigSpringChain.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 에셋 루트(`<RigAsset planar>`)의 칸과 자식 원소 이름입니다. `nodes` 의 줄은 종류마다 칸이 달라 `RigAsset` 이 종류를 고른 뒤 그 종류의 구조체로 읽는다. */
    REFLECT()
    struct SW_API RigAssetRootParams
    {
        REFLECT_BODY();

        static constexpr const utf8* kTargetsElement = "targets";
        static constexpr const utf8* kNodesElement   = "nodes";

        PROPERTY( Name = "planar" )
        bool _bPlanar{ SW_FALSE };
    };

    /** @brief 노드 종류 칸입니다. 에셋이 이 값으로 노드를 만든 뒤 나머지 칸을 읽는다. */
    REFLECT()
    struct SW_API RigNodeTypeParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "type", Required )
        hashed_string _type{};
    };

    /** @brief 모든 노드가 받는 공통 키입니다. 노드 종류마다의 구조체가 물려받는다. */
    REFLECT()
    struct SW_API RigNodeCommonParams : public RigNodeTypeParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "name", Required )
        hashed_string _name{};
        PROPERTY( Name = "weight", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _weight{ 1.0f };
        PROPERTY( Name = "weight_curve" )
        hashed_string _weightCurve{};
        PROPERTY( Name = "weight_slot" )
        hashed_string _weightSlot{};
        /** @brief 이 노드가 켜지는 가장 높은 LOD 등급(`AnimationLODState::_lodGrade`)입니다. 비면 모든 등급에서 켠다(언리얼 노드 LOD Threshold 의 -1). */
        PROPERTY( Name = "max_lod", Min = 0 )
        optional<int32> _maxLODGrade{};
        PROPERTY( Name = "enabled" )
        bool _bEnabled{ SW_TRUE }; ///< 적지 않으면 켜짐(에디터가 끈 노드만 `enabled="false"` 를 쓴다)
    };

    // ---- 제약 노드(`RigConstraintNodes`)

    // ---- IK 노드(RigIKNodes.cpp)

    /** @brief 다리 하나(`<feet><item root mid end/>`)의 칸입니다 — 발 디딤 · 보폭 워핑이 함께 쓴다. */
    REFLECT()
    struct SW_API RigLegParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "root", Required )
        hashed_string _root{};
        PROPERTY( Name = "mid", Required )
        hashed_string _mid{};
        PROPERTY( Name = "end", Required )
        hashed_string _end{};
    };

    /** @brief 보폭 워핑(`StrideWarping`)의 칸입니다. 모두 필수다. `0 < min_scale <= max_scale` 은 노드가 본다. */
    REFLECT()
    struct SW_API RigStrideWarpingParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        // 게임이 프레임마다 넣는 조절 값의 이름이다(`RigNode::setControl`).
        static constexpr utf8 kStrideScaleControl[] = "stride_scale"; ///< 보폭 배율
        static constexpr utf8 kDirectionXControl[]  = "direction_x";  ///< 모델 공간 이동 방향의 X
        static constexpr utf8 kDirectionZControl[]  = "direction_z";  ///< 모델 공간 이동 방향의 Z

        PROPERTY( Name = "pelvis", Required )
        hashed_string _pelvis{};
        PROPERTY( Name = "min_scale", Required )
        float32 _minScale{ 0.0f };
        PROPERTY( Name = "max_scale", Required )
        float32 _maxScale{ 0.0f };
        PROPERTY( Name = "max_pelvis_drop", Required, Min = 0.0, Units = m )
        float32 _maxPelvisDrop{ 0.0f };
        PROPERTY( NonEmpty, Name = "feet" )
        vector<RigLegParams> _listFoot{};
    };

    // ---- 2 차 동작 노드(`RigSecondaryNodes`)

    /** @brief 스프링 충돌체(`<colliders><item …/>`)의 모양과 붙을 곳입니다. `bone` · `target` 중 하나만 적는다(노드가 본다). */
    REFLECT()
    struct SW_API RigSpringColliderParams : public RigSpringCollider
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone" )
        hashed_string _boneName{};
        PROPERTY( Name = "target" )
        hashed_string _targetName{};
    };

    /** @brief 입자 하나의 물성(`<joints><item …/>`)입니다. 적지 않은 칸은 사슬 값이라 `optional` 이다(노드가 `RigSpringSettings::ParticleSettings` 로 채운다). */
    REFLECT()
    struct SW_API RigSpringJointParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "gravity" )
        optional<float3> _gravity{};
        PROPERTY( Name = "stiffness", Min = 0.0, Max = 1.0, Units = ratio )
        optional<float32> _stiffness{};
        PROPERTY( Name = "axis_pull", Min = 0.0, Units = "m/s" )
        optional<float32> _axisPull{};
        PROPERTY( Name = "damping", Min = 0.0, Max = 1.0, Units = ratio )
        optional<float32> _damping{};
        PROPERTY( Name = "radius", Min = 0.0, Units = m )
        optional<float32> _radius{};
    };

    /**
     * @brief 스프링 사슬(`SpringChain`)에서 물성 밖의 칸입니다. 물성 칸은 `RigSpringSettings` 의 PROPERTY 이고 같은 요소에서 함께 읽는다.
     * @details `gravity` 는 적었는지가 뜻(월드 중력 덮어쓰기)이라 `optional` 칸이다.
     */
    REFLECT()
    struct SW_API RigSpringChainParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "use_shared_colliders" )
        bool _bUseSharedColliders{ false };
        /** @brief 적으면 월드 중력 대신 이 값(덮어쓰기), 없으면 월드 중력 × `gravity_scale` 입니다. */
        PROPERTY( Name = "gravity" )
        optional<float3> _gravity{};
        PROPERTY( ChildElement, NonEmpty, Name = "bones" )
        vector<hashed_string> _listBone{};
        PROPERTY( Name = "colliders" )
        vector<RigSpringColliderParams> _listCollider{};
        PROPERTY( Name = "joints" )
        vector<RigSpringJointParams> _listJoint{};
    };
} // namespace sw

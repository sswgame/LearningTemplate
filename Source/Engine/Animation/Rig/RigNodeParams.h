/**
 * @file RigNodeParams.h
 * @brief 리그 파일(`*.rig.xml`)의 원소마다 받는 칸입니다 — 에셋 루트 · 대상 · 노드 공통 키 · 노드 종류마다의 키와 그 목록 원소(`<item>`).
 * @details 칸의 초기값이 "적지 않음" 값이고, 필수 · 범위 · 비면 안 되는 목록은 PROPERTY 가 정본이다. 노드 구조체는 공통 키(`RigNodeCommonParams`)를 물려받아 원소 하나를 한 번에 읽는다(`RigNode::readParams`).
 *          파일 키는 밑줄 이름이라 칸마다 `Name` 을 적는다.
 *          도 단위로 적는 스칼라 각은 `Radians` 칸이라 읽는 입구가 라디안으로 담는다(파일 글은 도). 오일러 각은 `EulerAngles` 칸이고 노드가 쿼터니언으로 옮긴다.
 *          언리얼 애님 노드의 UPROPERTY 파라미터 구조체 자리다 — 키 · 기본값 · 범위를 한 곳에 둔다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Rig/RigIKSolver.h"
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

    /** @brief 위치 · 회전 제약(`Position` · `Rotation`)의 칸입니다. */
    REFLECT()
    struct SW_API RigConstraintParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "target", Required )
        hashed_string _target{};
        PROPERTY( Name = "maintain_offset" )
        bool _bMaintainOffset{ false };
    };

    /** @brief 변환 복사(`CopyTransform`)의 칸입니다. 위치 · 회전을 고를 수 있다. */
    REFLECT()
    struct SW_API RigCopyTransformParams : public RigConstraintParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "position" )
        bool _bPosition{ true };
        PROPERTY( Name = "rotation" )
        bool _bRotation{ true };
    };

    /** @brief 부모 바꾸기(`ParentSwitch`)의 칸입니다. */
    REFLECT()
    struct SW_API RigParentSwitchParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "initial" )
        uint32 _initial{ 0 };
        PROPERTY( Name = "settle", Min = 0.0, Units = s )
        Duration _settleTime{};
        PROPERTY( ChildElement, Required, NonEmpty, Name = "parents" )
        vector<hashed_string> _listParent{};
    };

    /** @brief 거리 제한(`Distance`)의 칸입니다. `min <= max` 는 노드가 본다. */
    REFLECT()
    struct SW_API RigDistanceParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "target", Required )
        hashed_string _target{};
        PROPERTY( Name = "min", Min = 0.0, Units = m )
        float32 _min{ 0.0f };
        PROPERTY( Name = "max", Required, Min = 0.0, Units = m )
        float32 _max{ 1.0f };
    };

    /** @brief 회전 범위 제한(`LimitRotation`)의 칸입니다. 각은 [피치, 요, 롤] 도 단위다. */
    REFLECT()
    struct SW_API RigLimitRotationParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "min_degrees", Required )
        EulerAngles _min{};
        PROPERTY( Name = "max_degrees", Required )
        EulerAngles _max{};
    };

    /** @brief 본과 몫 한 쌍(`<item bone weight>`)입니다 — 트위스트 분배가 쓴다. */
    REFLECT()
    struct SW_API RigBoneWeightParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "weight", Required )
        float32 _weight{ 0.0f };
    };

    /** @brief 트위스트 분배(`TwistDistribution`)의 칸입니다. */
    REFLECT()
    struct SW_API RigTwistDistributionParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "source", Required )
        hashed_string _source{};
        PROPERTY( Name = "axis" )
        float3 _axis{ 0.0f, 1.0f, 0.0f };
        PROPERTY( ChildElement, Required, NonEmpty, Name = "bones" )
        vector<RigBoneWeightParams> _listBone{};
    };

    /** @brief 본 스케일(`ScaleBone`)의 칸입니다. 성분이 음수가 아닌지는 노드가 본다. */
    REFLECT()
    struct SW_API RigScaleBoneParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "scale" )
        float3 _scale{};
    };

    // ---- IK 노드(RigIKNodes.cpp)

    /** @brief 2 본 IK(`TwoBoneIK`)의 칸입니다. */
    REFLECT()
    struct SW_API RigTwoBoneIKParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "root", Required )
        hashed_string _root{};
        PROPERTY( Name = "mid", Required )
        hashed_string _mid{};
        PROPERTY( Name = "end", Required )
        hashed_string _end{};
        PROPERTY( Name = "target", Required )
        hashed_string _target{};
        PROPERTY( Name = "pole" )
        hashed_string _pole{};
        PROPERTY( Name = "match_rotation" )
        bool _bMatchRotation{ false };
        PROPERTY( Name = "keep_end_rotation" )
        bool _bKeepEndRotation{ true };
        /** @brief 체형이 사슬을 줄인 비만큼 목표를 뿌리 쪽으로 당깁니다(사슬에 맞춰 잡는 자리 — 두 손 견착). 길어진 사슬은 밀지 않습니다. */
        PROPERTY( Name = "scale_reach" )
        bool _bScaleReach{ false };
    };

    /**
     * @brief 두 마디 사슬(팔 · 다리)을 푸는 노드(`TwoBoneIK` · `FootPlacement`)가 노드 칸과 같은 요소에서 함께 읽는 풀이 칸입니다(`RigTwoBoneSettings` 로 옮긴다).
     * @details 둘 다 적지 않으면 지금까지와 같다 — 굽는 쪽은 애니메이션이 굽은 쪽만 보고, 목표까지 곧게 편다.
     */
    REFLECT()
    struct SW_API RigLimbSolveParams
    {
        REFLECT_BODY();

        /** @brief 가운데 관절이 굽는 쪽입니다(레퍼런스 포즈의 모델 공간 방향 — 무릎은 앞, 팔꿈치는 뒤). 곧게 편 사슬이 이쪽으로 굽습니다. 극점(`pole`)이 있으면 극점이 정합니다(목표 방향과 나란할 때만 이 값). */
        PROPERTY( Name = "bend_direction" )
        float3 _bendDirection{};
        /** @brief 사슬 길이의 이 비율부터 목표를 부드럽게 따라갑니다(1 이면 끔). 다 펴지는 순간 관절이 튀지 않습니다(언리얼 Leg IK 의 Soft Percent Length). */
        PROPERTY( Name = "soft_ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _softRatio{ 1.0f };
    };

    /** @brief 관절 제한(`<limits><item …/>`) 하나의 칸입니다. 파일의 각은 도 단위다(`Radians`). */
    REFLECT()
    struct SW_API RigJointLimitParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "type", Required )
        RigJointLimitType _type{ RigJointLimitType::None };
        PROPERTY( Name = "swing_degrees" )
        Radians _swingLimit{ Radians::fromDegrees( 180.0f ) };
        PROPERTY( Name = "twist_degrees" )
        Radians _twistLimit{ Radians::fromDegrees( 180.0f ) };
        PROPERTY( Name = "axis" )
        float3 _axis{ 1.0f, 0.0f, 0.0f };
        PROPERTY( Name = "min_degrees" )
        Radians _minAngle{ Radians::fromDegrees( -180.0f ) };
        PROPERTY( Name = "max_degrees" )
        Radians _maxAngle{ Radians::fromDegrees( 180.0f ) };
    };

    /** @brief 사슬 IK(`FABRIKChain`)의 칸입니다. */
    REFLECT()
    struct SW_API RigChainIKParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "target", Required )
        hashed_string _target{};
        PROPERTY( Name = "iterations", Min = 1 )
        uint32 _iterations{ RigChainSettings{}._iterationCount };
        PROPERTY( Name = "tolerance", Min = 0.0, Units = m )
        float32 _tolerance{ RigChainSettings{}._tolerance };
        PROPERTY( Name = "match_rotation" )
        bool _bMatchRotation{ false };
        PROPERTY( ChildElement, Required, NonEmpty, Name = "bones" )
        vector<hashed_string> _listBone{};
        PROPERTY( ChildElement, Name = "limits" )
        vector<RigJointLimitParams> _listLimit{};
    };

    /** @brief CCD 사슬 IK(`CCDChain`)의 칸입니다 — 한 관절이 한 번에 도는 상한을 더 받는다. */
    REFLECT()
    struct SW_API RigCCDChainParams : public RigChainIKParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "max_step_degrees", Min = 0.0, Max = 180.0 )
        Radians _maxStep{ Radians::fromDegrees( 180.0f ) };
    };

    /**
     * @brief 조준 사슬의 본 하나(`<chain><item bone weight max_degrees/>`)입니다. 본은 남은 회전의 `weight` 몫을 받되, 애니메이션 방향에서 `max_degrees` 를 넘게 돌지 않습니다.
     * @details 머리 · 목 · 등뼈에 시선을 나눌 때 본마다 상한을 따로 둔다(언리얼 Control Rig 의 Aim 체인 · Look At 의 본별 제한과 같은 자리).
     */
    REFLECT()
    struct SW_API RigAimChainParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "weight", Required, Min = 0.0, Max = 1.0 )
        float32 _weight{ 0.0f };
        PROPERTY( Name = "max_degrees", Min = 0.0, Max = 180.0 )
        Radians _maxAngle{ Radians::fromDegrees( 180.0f ) };
    };

    /** @brief 조준(`Aim`)의 칸입니다. */
    REFLECT()
    struct SW_API RigAimParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "target", Required )
        hashed_string _target{};
        PROPERTY( Name = "aim_axis" )
        float3 _aimAxis{ 0.0f, 0.0f, 1.0f };
        PROPERTY( Name = "max_degrees", Min = 0.0, Max = 180.0 )
        Radians _maxAngle{ Radians::fromDegrees( 180.0f ) };
        /** @brief 켜면 `aim_axis` 는 레퍼런스 포즈의 모델 공간 방향이다(캐릭터 앞 +Z) — 본 로컬 축을 모르는 임포트 리그(UBC · Mixamo)도 같은 데이터로 쓴다. 묶을 때 본 로컬로 바꾼다. */
        PROPERTY( Name = "aim_axis_in_model" )
        bool _bAimAxisInModel{ false };
        /**
         * @brief 겨누는 선이 나가는 점입니다(본 원점에서의 오프셋 — 머리 본의 눈, 손 본의 총구). 본 원점이 아니라 이 점에서 `aim_axis` 로 나간 선이 목표를 지납니다.
         * @details 가까운 목표일수록 차이가 크다(눈이 머리 본에서 10 cm 떨어져 있으면 50 cm 앞 목표에서 11 도). `aim_axis_in_model` 이면 레퍼런스 포즈의 모델 공간 값이다.
         */
        PROPERTY( Name = "offset", Units = m )
        float3 _offset{};
        /**
         * @brief 적으면 조준 뒤 이 축이 모델의 위(+Y)를 향하도록 조준 방향 둘레로 돌립니다 — 옆과 위를 함께 볼 때 머리가 기울지 않습니다. 적지 않으면(0) 애니메이션의 기울기를 지킵니다.
         * @details 본 로컬 축이고 `aim_axis_in_model` 이면 레퍼런스 포즈의 모델 공간 방향이다(언리얼 Look At 의 Look Up Axis, ozz `IKAimJob` 의 up · pole_vector 자리). 평면 리그에서는 쓰지 않는다.
         *          `aim_axis` 와 나란하면 읽기 오류다. 조준이 똑바로 위 · 아래를 지나면 위 방향이 정해지지 않아 뒤집힌다 — `max_degrees` 로 조준이 수직에 닿지 않게 둔다.
         */
        PROPERTY( Name = "up_axis" )
        float3 _upAxis{};
        PROPERTY( ChildElement, Name = "chain" )
        vector<RigAimChainParams> _listChain{};
    };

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

    /** @brief 발 디딤(`FootPlacement`)의 칸입니다. */
    REFLECT()
    struct SW_API RigFootPlacementParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "pelvis", Required )
        hashed_string _pelvis{};
        PROPERTY( Name = "trace_up", Min = 0.0, Units = m )
        float32 _traceUp{ 0.5f };
        PROPERTY( Name = "trace_down", Min = 0.0, Units = m )
        float32 _traceDown{ 0.75f };
        PROPERTY( Name = "max_pelvis_drop", Min = 0.0, Units = m )
        float32 _maxPelvisDrop{ 0.4f };
        PROPERTY( Name = "max_raise", Min = 0.0, Units = m )
        float32 _maxRaise{ 0.5f };
        PROPERTY( Name = "interp_speed", Min = 0.0 )
        float32 _interpSpeed{ 15.0f };
        PROPERTY( Name = "align_to_normal" )
        bool _bAlignToNormal{ true };
        PROPERTY( Name = "max_align_degrees", Min = 0.0, Max = 90.0 )
        Radians _maxAlignAngle{ Radians::fromDegrees( 30.0f ) };
        /** @brief 눈 · 모래 속(`RigCharacterInput::getHighStep`)에서 든 발을 애니메이션 든 높이의 몇 배 더 올릴지입니다. 0 이면 걸음 모양을 바꾸지 않는다. */
        PROPERTY( Name = "high_step_gain", Min = 0.0 )
        float32 _highStepGain{ 1.0f };
        PROPERTY( ChildElement, Required, NonEmpty, Name = "feet" )
        vector<RigLegParams> _listFoot{};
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
        PROPERTY( ChildElement, Required, NonEmpty, Name = "feet" )
        vector<RigLegParams> _listFoot{};
    };

    /** @brief 전신 IK 사슬(`<chains><item …>`) 하나의 칸입니다. */
    REFLECT()
    struct SW_API RigFullBodyChainParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "target", Required )
        hashed_string _target{};
        PROPERTY( Name = "weight", Min = 0.0 )
        float32 _weight{ 1.0f };
        PROPERTY( Name = "match_rotation" )
        bool _bMatchRotation{ false };
        PROPERTY( ChildElement, Required, NonEmpty, Name = "bones" )
        vector<hashed_string> _listBone{};
    };

    /** @brief 전신 IK(`FullBodyIK`)의 칸입니다. */
    REFLECT()
    struct SW_API RigFullBodyIKParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "pelvis", Required )
        hashed_string _pelvis{};
        PROPERTY( Name = "max_pelvis_offset", Required, Min = 0.0, Units = m )
        float32 _maxPelvisOffset{ 0.0f };
        PROPERTY( Name = "pelvis_iterations", Min = 1 )
        uint32 _pelvisIterations{ 4 };
        PROPERTY( ChildElement, Required, NonEmpty, Name = "chains" )
        vector<RigFullBodyChainParams> _listChain{};
        PROPERTY( Name = "iterations", Min = 1 )
        uint32 _iterations{ RigChainSettings{}._iterationCount };
        PROPERTY( Name = "tolerance", Min = 0.0, Units = m )
        float32 _tolerance{ RigChainSettings{}._tolerance };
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

    /** @brief 입자 하나의 물성(`<joints><item …/>`)입니다. 적지 않은 칸은 사슬 값이라 `optional` 이다(노드가 `RigSpringParticleSettings` 로 채운다). */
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
        PROPERTY( ChildElement, Required, NonEmpty, Name = "bones" )
        vector<hashed_string> _listBone{};
        PROPERTY( ChildElement, Name = "colliders" )
        vector<RigSpringColliderParams> _listCollider{};
        PROPERTY( ChildElement, Name = "joints" )
        vector<RigSpringJointParams> _listJoint{};
    };

    /** @brief 지글 노드(`type="Jiggle"`)의 속성 칸입니다. */
    REFLECT()
    struct SW_API RigJiggleNodeParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "group", Required )
        hashed_string _group{};
        PROPERTY( Name = "use_shared_colliders" )
        bool _bUseSharedColliders{ false };
        PROPERTY( ChildElement, Required, NonEmpty, Name = "bones" )
        vector<hashed_string> _listBone{};
    };

    /** @brief 포즈의 모프 가중치(`<morphs><item morph weight/>`) 하나입니다. */
    REFLECT()
    struct SW_API RigDriverMorphParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "morph", Required )
        hashed_string _morph{};
        PROPERTY( Name = "weight", Required )
        float32 _weight{ 0.0f };
    };

    /** @brief 포즈의 보정 본(`<bones><item bone rotation translation/>`) 하나입니다. */
    REFLECT()
    struct SW_API RigCorrectiveBoneParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "rotation" )
        EulerAngles _rotation{};
        PROPERTY( Name = "translation", Units = m )
        float3 _translation{};
    };

    /** @brief 구동 포즈(`<poses><item …>`) 하나의 칸입니다. */
    REFLECT()
    struct SW_API RigDriverPoseParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "name", Required )
        hashed_string _name{};
        PROPERTY( Name = "rotation", Required )
        EulerAngles _rotation{};
        PROPERTY( ChildElement, Name = "morphs" )
        vector<RigDriverMorphParams> _listMorph{};
        PROPERTY( ChildElement, Name = "bones" )
        vector<RigCorrectiveBoneParams> _listBone{};
    };

    /** @brief 포즈 구동(`PoseDriver`)의 칸입니다. */
    REFLECT()
    struct SW_API RigPoseDriverParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "driver", Required )
        hashed_string _driver{};
        PROPERTY( Name = "radius_degrees", Min = 1.0, Max = 180.0 )
        Radians _radius{ Radians::fromDegrees( 45.0f ) };
        /** @brief 이보다 작은 포즈 가중치는 0 으로 둔다(언리얼 RBF WeightThreshold) — 가우스 핵은 먼 포즈도 0 이 아니라 모든 포즈의 보정을 늘 내던 것을 막는다. */
        PROPERTY( Name = "weight_threshold", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _weightThreshold{ 0.001f };
        PROPERTY( ChildElement, Required, NonEmpty, Name = "poses" )
        vector<RigDriverPoseParams> _listPose{};
    };
} // namespace sw

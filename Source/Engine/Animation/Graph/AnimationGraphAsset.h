/**
 * @file AnimationGraphAsset.h
 * @brief 에디터와 런타임이 함께 쓰는 애니메이션 그래프 XML 에셋입니다.
 * @details 원소마다 받는 칸은 스키마(`AnimationGraphParams.h`)의 `PROPERTY` 가 정본이고 `XMLFields::readProperties` · `writeProperties` 가 읽고 쓴다. 여기 코드는 원소 구조와 칸 사이의 의미만 본다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/AnimationPlayer.h"
#include "Engine/Animation/Graph/AnimationBoneMaskDef.h"
#include "Engine/Animation/Graph/BlendSpace.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Asset/GraphCommentBox.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AssetComposeContext;

    /**
     * @enum AnimationLayerBlend
     * @brief 레이어가 아래 포즈에 합쳐지는 방법입니다(XML "blend"). 모르는 표기는 로드 오류입니다.
     */
    ENUM()
    enum class AnimationLayerBlend : uint8
    {
        Override = 0, ///< 마스크 안의 본을 가중치만큼 레이어 포즈로 섞습니다(상체만 조준).
        Additive,     ///< 레이어 클립의 시각 0 포즈 기준 차이를 가중치만큼 더합니다(숨쉬기, 맞음 움찔).
        /**
         * Override 와 같되 마스크의 맨 위 뼈(부모가 마스크 밖인 뼈)는 레이어 클립의 메시 공간 방향을 따릅니다. 엉덩이째 몸을 돌려 선 클립(두 손 사격 자세)을
         * 다른 하체 위에 얹으면 부모 기준 덮기는 팔이 옆을 향한다 — 언리얼 Layered blend per bone 의 Mesh Space Rotation Blend 와 같은 자리다.
         */
        OverrideMeshSpace,
    };
} // namespace sw

namespace sw
{
    /**
     * @struct AnimationGraphLayerDef
     * @brief 그래프의 레이어 하나입니다(XML "layers" 항목). 상태 기계 결과 위에 클립 하나를 마스크 안의 본에 가중치만큼 얹습니다.
     * @details XML 형식은 `<layer name="UpperBody" clip="Aim" mask="UpperBody" weight="1" blend="Override" loopMode="Loop" weight_param="AimWeight" />` 이다.
     *          name, weight, blend 는 필수이고 clip 과 slot 은 둘 중 하나만 적는다. "mask" 를 적지 않으면 모든 본이고, 적었는데 "bone_masks" 에 없으면 로드 오류다.
     *          `slot="UpperBody"` 는 클립 대신 다른 그래프의 포즈를 얹는 연결 레이어다(언리얼 Linked Anim Layers). 그래프는 슬롯만 적고, 쓰는 쪽(`SkeletalAnimatorComponent::_listLinkedLayer`)이
     *          그래프 파일로 채운다. 채우지 않은 슬롯은 얹지 않는다 — 무기가 없는 캐릭터처럼 비어 있는 것이 정상인 자리다.
     *          "weight_param" 이 있으면 매 프레임 그 파라미터 값(0..1 로 자름)이 가중치다(게임 코드가 레이어 번호를 몰라도 파라미터로 켜고 끈다).
     *          언리얼 Layered Blend Per Bone, 유니티 Animator 레이어(마스크, 가중치, Override/Additive)에 해당한다.
     *          PROPERTY 가 `<layers><layer>` 의 키 · 필수 · 범위의 정본이다(칸 순서가 쓰는 속성 순서다).
     */
    REFLECT()
    struct SW_API AnimationGraphLayerDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Name = "clip" )
        hashed_string _clipName{}; ///< 이 레이어가 재생할 클립 이름이다. `slot` 과 둘 중 하나만 적는다.
        PROPERTY( Name = "slot" )
        hashed_string _slotName{}; ///< 비어 있지 않으면 `_clipName` 대신 쓰는 쪽이 채우는 연결 레이어 슬롯이다(`SkeletalAnimatorComponent::_listLinkedLayer`). 비어 있는 슬롯은 아무것도 얹지 않는다.
        PROPERTY( Name = "mask" )
        hashed_string _maskName{}; ///< 비었으면 모든 본이다.
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _weight{ 1.0f };
        PROPERTY( Required )
        AnimationLayerBlend _blend{ AnimationLayerBlend::Override };
        PROPERTY( Tooltip = "Once or Loop (PingPong is rejected on load)" )
        LoopMode _loopMode{ LoopMode::Loop };
        PROPERTY( Name = "weight_param" )
        hashed_string _weightParameter{}; ///< 비었으면 `_weight` 를 그대로 쓴다.
        PROPERTY( Min = 0.0, Units = s )
        Duration _halfLife{}; ///< 다시 시작할 때 끊긴 포즈에서 이어 가는 반감기다. 0 이면 즉시 새 포즈다
        PROPERTY( Name = "max_lod", Min = 0 )
        optional<int32> _maxLODGrade{}; ///< 유닛의 LOD 등급이 이보다 높으면 가중치를 페이드로 내려 끈다(비면 항상 얹는다)
    };
} // namespace sw

namespace sw
{
    class ValidationContext;
    class XMLNode;

    /**
     * @enum AnimationBlendSpaceNotifyMode
     * @brief 블렌드 스페이스 상태가 표본 클립의 알림을 내는 방법입니다(XML "blend_space"."notify": `All` · `HighestWeight` · `None`). 모르는 표기는 로드 오류입니다.
     * @details 언리얼 블렌드 스페이스의 Notify Trigger Mode 와 같다. 키를 적지 않으면 `All` 이다 — 언리얼의 기본값이고, 유니티 블렌드 트리도 섞이는 클립의 이벤트를 모두 낸다.
     *          알림의 출처(`AnimationFiredNotify::_pSource`)는 표본 클립이고 시각은 그 클립의 시각이다. 가중치는 상태 가중치 × 표본 가중치다.
     */
    ENUM()
    enum class AnimationBlendSpaceNotifyMode : uint8
    {
        All = 0,       ///< 가중치가 0 보다 큰 표본의 알림을 모두 냅니다(받는 쪽이 가중치로 거릅니다).
        HighestWeight, ///< 가중치가 가장 큰 표본 하나의 알림만 냅니다(발소리가 두 번 울리지 않습니다).
        None,          ///< 알림을 내지 않습니다.
    };

    /**
     * @struct AnimationGraphBlendSpaceDef
     * @brief 블렌드 스페이스 상태의 데이터입니다(XML 노드의 "blend_space"). 축 파라미터 이름과 표본(클립 이름, 위치)을 가집니다.
     * @details XML 형식은 `<blend_space x="Speed" y="Direction" min_x="0" max_x="6" min_y="-180" max_y="180" notify="HighestWeight"><samples><sample clip="Idle" x="0" y="0" />…</samples></blend_space>` 이다.
     *          "y" 를 적지 않으면 1D 다. 축 범위는 x 는 필수, 2D 면 y 도 필수다.
     *          표본이 없거나, 클립 이름이나 "x" 파라미터가 비거나, "notify" 표기를 모르거나, 축 범위가 비거나, 표본이 범위 밖이거나 겹치거나,
     *          2D 표본이 넓이를 이루지 못하면 로드 오류다.
     */
    struct AnimationGraphBlendSpaceDef
    {
        BlendSpace                    _space;                                            /**< 표본과 축 수입니다. 표본이 없으면 블렌드 스페이스 상태가 아닙니다. */
        hashed_string                 _parameterX;                                       /**< x 축 파라미터 이름(`AnimationParameterSet`)입니다. */
        hashed_string                 _parameterY;                                       /**< y 축 파라미터 이름입니다. 1D 면 비어 있습니다. */
        AnimationBlendSpaceNotifyMode _notifyMode{ AnimationBlendSpaceNotifyMode::All }; /**< 표본 클립의 알림을 내는 방법(XML "notify", 선택)입니다. */
    };
} // namespace sw

namespace sw
{
    /**
     * @enum AnimationMirrorAxis
     * @brief `Mirror` 포즈 노드가 모델 공간에서 뒤집는 축입니다(XML "mirror_axis" — 그 축에 수직인 면으로 비춘다). `None` 은 적지 않음이고 `Mirror` 에는 로드 오류입니다.
     * @details 언리얼 `UMirrorDataTable::CoordinateAxis` 자리다. 축은 스켈레톤의 좌우가 모델 공간의 어느 축인지(임포트 규약)에 달렸다.
     */
    ENUM()
    enum class AnimationMirrorAxis : uint8
    {
        None = 0, ///< 적지 않았습니다.
        X,        ///< YZ 면으로 비춥니다(X 가 좌우인 스켈레톤).
        Y,        ///< XZ 면으로 비춥니다.
        Z,        ///< XY 면으로 비춥니다.
    };

    /**
     * @struct AnimationMontageSection
     * @brief `Montage` 포즈 노드의 섹션 하나입니다(XML `<sections><section name="Loop" start="0.4" next="Loop" branch_param="Release" branch="End" />`).
     * @details 언리얼 AnimMontage 섹션과 같다. 섹션은 시작 시각만 적고 다음 섹션의 시작(마지막은 입력 클립 끝)에서 끝난다. 끝에 닿으면 `next` 로 간다(비면 그 자리에서 멈춘다 — 노드의 끝).
     *          분기: `branch_param` 의 불 파라미터가 켜져 있으면 `next` 대신 `branch` 로 간다(언리얼에서 게임 코드가 `Montage_SetNextSection` 으로 바꾸는 자리를 그래프 파라미터로 둔다).
     *          PROPERTY 가 `<sections><section>` 의 키 정본이다.
     */
    REFLECT()
    struct SW_API AnimationMontageSection
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{}; /**< 섹션 이름입니다. 노드 안에서 유일합니다. */
        PROPERTY( Name = "start", Required, Min = 0.0, Units = s )
        float32 _startSeconds{ 0.0f }; /**< 입력 클립에서의 시작 시각(초)입니다. 앞 섹션보다 커야 합니다. */
        PROPERTY()
        hashed_string _next{}; /**< 끝에 닿으면 갈 섹션입니다. 비면 멈춥니다. */
        PROPERTY( Name = "branch_param" )
        hashed_string _branchParameter{}; /**< 켜져 있으면 `_branch` 로 가는 불 파라미터입니다(선택). */
        PROPERTY()
        hashed_string _branch{}; /**< 분기할 섹션입니다(`_branchParameter` 와 함께 적는다). */
    };

    /**
     * @struct AnimationGraphPoseNodeDef
     * @brief 포즈 노드 상태의 데이터입니다(XML 노드의 "pose_node").
     * @details XML 형식은 `<pose_node type="BlendPoses" weight="WaveWeight"><inputs><item>Idle</item><item>Wave</item></inputs></pose_node>` 이다.
     *          종류는 포즈 노드 표(`AnimationPoseNodeRegistrySubsystem`)의 이름이고, 입력 수와 종류가 요구하는 칸(`BlendPoses` 의 weight, `Mirror` 의 mirror_axis, `Montage` 의 sections)은
     *          그 종류의 계약이다(`AnimationPoseNodeType::_validate`). 모르는 종류 · 계약 위반은 로드 오류다(기본값으로 채우지 않는다).
     *          PROPERTY 가 `<pose_node>` 속성의 정본이다. 입력(`<inputs><item>`)과 섹션(`<sections>`)은 자식 원소라 `PROPERTY( HandRead )` 칸이고 `AnimationGraphAsset` 이 채운다.
     */
    REFLECT()
    struct SW_API AnimationGraphPoseNodeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _type{}; /**< 노드 종류 이름(`AnimationPoseNodeRegistrySubsystem`)입니다. 비면 포즈 노드 상태가 아닙니다. */
        PROPERTY( HandRead, Name = "inputs" )
        vector<hashed_string> _listInput; /**< 입력 클립 이름입니다(그래프 플레이어의 클립 풀이로 찾습니다). */
        PROPERTY( Name = "weight" )
        hashed_string _weightParameter; /**< 섞기 가중치 파라미터 이름(`AnimationParameterSet`)입니다. */
        PROPERTY( Name = "mirror_axis" )
        AnimationMirrorAxis _mirrorAxis{ AnimationMirrorAxis::None }; /**< `Mirror` 가 뒤집는 축입니다. */
        PROPERTY( HandRead, Name = "sections" )
        vector<AnimationMontageSection> _listSection; /**< `Montage` 의 섹션입니다(XML `<sections>`, 적은 순서 = 시작 시각 순서). */
    };
} // namespace sw

namespace sw
{
    /** @brief 애니메이션 그래프 노드입니다. */
    struct AnimationGraphNode
    {
        string _name;    /**< 노드 이름. 클립을 묶는 열쇠입니다. */
        uint32 _id{ 0 }; /**< 그래프 안에서 유일한 노드 id 입니다. 1 이상이어야 합니다. */
        /** @brief 그래프 에디터에서의 노드 위치입니다. XML 키는 "x", "y" 그대로라 파일 형식은 바뀌지 않습니다. */
        float2 _position{ 40.0f, 40.0f };
        /**
         * @brief 이 상태에 있는 동안 들어갈 동기 그룹 이름입니다(XML "sync_group", 선택). 같은 그룹의 재생은 가장 무거운 쪽의 위상을 따릅니다.
         * @details 언리얼 애님 그래프의 Sync Group, 유니티 블렌드 트리의 동기화에 해당한다. 비어 있으면 컴포넌트가 정한 그룹을 그대로 쓴다.
         */
        hashed_string _syncGroup{};
        /** @brief 블렌드 스페이스 상태의 데이터입니다(XML "blend_space", 선택). 표본이 없으면 이름이 곧 클립인 보통 상태입니다. */
        AnimationGraphBlendSpaceDef _blendSpace{};
        /** @brief 포즈 노드 상태의 데이터입니다(XML "pose_node", 선택). 블렌드 스페이스와 함께 적으면 로드 오류입니다. */
        AnimationGraphPoseNodeDef _poseNode{};
        /**
         * @brief 이 상태의 반복 방식입니다(XML "loopMode", 선택, `Once` · `Loop`). 값이 없으면 적지 않았다는 뜻입니다 — 직접 재생은 호출한 쪽이 정하고, "끝나면 다음"으로 들어오면 반복하지 않습니다.
         *        `PingPong` 은 애니메이션 커서가 못 하므로 로드 오류다.
         */
        optional<LoopMode> _loopMode{};
        /**
         * @brief 블렌드 스페이스 상태가 모든 표본을 섞는 가장 높은 LOD 등급입니다(XML "max_lod", 선택, 블렌드 스페이스 상태만 — 다른 상태에 적으면 로드 오류).
         * @details 등급이 넘으면 가장 무거운 표본 하나로 페이드해 접는다(섞는 표본 수만큼 샘플 비용이 준다). 비면 항상 섞는다.
         */
        optional<int32> _maxLODGrade{};

        /** @brief 블렌드 스페이스 상태인지 반환합니다. */
        bool hasBlendSpace() const { return _blendSpace._space.getSampleCount() > 0; }
        /** @brief 포즈 노드 상태인지 반환합니다. */
        bool hasPoseNode() const { return _poseNode._type.empty() == false; }
    };
} // namespace sw

namespace sw
{
    /**
     * @enum AnimationConditionKind
     * @brief 전이 조건의 종류입니다. XML 은 링크의 자식 원소로 가른다(없음 · `<condition>` · `<trigger>`). 유니티 AnimatorConditionMode 의 If 와 비교 모드를 나눈 것이다.
     */
    ENUM()
    enum class AnimationConditionKind : uint8
    {
        None = 0, ///< 조건이 없습니다. 현재 상태가 반복 없이 끝나면 넘어갑니다("끝나면 다음").
        Compare,  ///< 파라미터를 `_compare` 로 값과 비교합니다.
        Trigger,  ///< 트리거가 켜져 있습니다. 전이가 일어나면 끕니다.
    };
} // namespace sw

namespace sw
{
    /**
     * @enum AnimationBlendMode
     * @brief 전이가 포즈를 잇는 방식입니다(XML 링크의 "blend_mode": `Crossfade` · `Inertialization`). 모르는 표기는 로드 오류입니다.
     * @details 키를 적지 않은 링크는 `Crossfade` 다 — 이 필드의 데이터 기본값이며, 이 필드가 생기기 전 파일의 뜻과 같다.
     */
    ENUM()
    enum class AnimationBlendMode : uint8
    {
        Crossfade = 0,   ///< 두 재생을 함께 샘플해 "blend" 길이 동안 섞습니다.
        Inertialization, ///< 새 재생 하나만 샘플하고, 끊긴 순간과의 차이를 "half_life" 반감기로 풀어 냅니다(`PoseInertializer`).
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 애니메이션 그래프 링크(상태 전이)입니다.
     * @details PROPERTY 가 `<link>` 속성의 정본이다(칸 순서가 쓰는 속성 순서다). 조건은 자식 원소(`<condition>` · `<trigger>`, `AnimationGraphLinkShape`)에서 옮겨 담는다.
     */
    REFLECT()
    struct SW_API AnimationGraphLink
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        uint32 _id{ 0 }; /**< 그래프 안에서 유일한 링크 id 입니다. */
        PROPERTY( Name = "from", Required )
        uint32 _fromNode{ 0 }; /**< 출발 노드 id 입니다. */
        PROPERTY( Name = "to", Required )
        uint32 _toNode{ 0 }; /**< 도착 노드 id 입니다. */
        PROPERTY( Min = 0.0, Units = s )
        optional<Duration> _blend{}; /**< 크로스페이드 길이입니다. 적지 않으면 비어 플레이어 기본값을 쓰고, 적은 0 은 바로 바꾼다. */
        PROPERTY( Name = "blend_mode" )
        AnimationBlendMode _blendMode{ AnimationBlendMode::Crossfade }; /**< 포즈를 잇는 방식입니다. */
        /** @brief inertialization 반감기입니다. "blend_mode" 가 "inertialization" 이면 반드시 0 보다 큰 값을 적어야 합니다(없으면 로드 오류). */
        PROPERTY( Min = 0.0, Units = s )
        Duration               _halfLife{};
        hashed_string          _parameter;         /**< 조건 파라미터 이름(XML "condition" · "trigger" 의 "param")입니다. */
        float32                _threshold{ 0.0f }; /**< 조건 비교값(XML "condition"."value")입니다. */
        AnimationConditionKind _condition{ AnimationConditionKind::None };
        CompareOp              _compare{ CompareOp::Equal }; /**< `Compare` 조건의 비교(XML "condition"."op")입니다. */

        /** @brief 조건이 지금 파라미터 값으로 참인지 봅니다. 조건이 없으면 false 입니다(끝나면 다음은 따로 봅니다). */
        bool isConditionMet( float32 parameterValue ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @class AnimationGraphAsset
     * @brief BlendSpace 와 SpriteAnimator 가 노드 이름을 함께 쓰는 XML 그래프입니다.
     * @details 루트에 `_base="<그래프>"` 를 적으면 차이만 적는다(`DataInheritance`). 상태는 이름, 전이는 id, 레이어와 본 마스크는 이름, 주석은 id 가 열쇠다.
     *          상태의 열쇠가 id 가 아니라 이름인 까닭: 부모와 자식이 따로 더한 상태의 id 가 겹치면 조용히 한 상태로 합쳐지지 않고 "id 가 겹친다" 는 오류로 드러난다.
     *          `blend_space` · `pose_node` · `condition` 은 통째로 바뀐다(빈 원소는 비운다). 표본 일부만 다른 상태보다, 상태를 바꾸는 쪽이 뜻이 분명하다.
     *          언리얼 Animation Blueprint 자식(Asset Override 로 클립만 바꾼다)과 유니티 Override Controller 는 구조를 못 바꾸지만 여기는 상태와 전이도 더하고 뺀다(기억에 의존).
     *          LOD 규칙(레이어 · 블렌드 스페이스 상태의 `max_lod`)도 칸이라 변형은 `<layer name="Aim" max_lod="1" />` 처럼 그 칸만 적는다 — 먼 NPC 변형이 바탕 그래프를
     *          복사하지 않고 끄는 등급만 바꾼다(언리얼은 노드마다 LOD Threshold 를 그래프 안에 적어 자식 블루프린트가 바꿀 수 없다, 기억에 의존).
     */
    class SW_API AnimationGraphAsset
    {
    public:
        /** @brief 읽는 동안의 할당 태그입니다 — 그래프는 공유 캐시 로더 없이 컴포넌트 · 에디터가 직접 읽는다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::Animation;
        /** @brief 애니메이션 그래프 파일의 접미사입니다. 에디터 종류 등록(`Editor/AssetTypeActions`)이 이 값을 씁니다. */
        static constexpr string_view kExtension = ".animgraph.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };

        /**
         * @brief 파라미터 선언입니다(XML `<parameters><parameter name="Move" kind="Float" value="0" /></parameters>`, 값은 기본값). 유니티 Animator Controller 의 Parameters 목록 자리다.
         * @details 그래프 안의 이름(전이 조건 · 트리거 · 블렌드 축 · 레이어 가중치 · 포즈 노드 가중치 · 몽타주 분기)은 로드에서 이 목록과 대조해 없거나 종류가 틀리면 로드 오류다.
         *          애니메이터가 이 목록으로 `AnimationParameterSet::declare` 를 부르므로 코드가 선언에 없는 키를 쓰면 오류다.
         */
        vector<AnimationParameterEntry> _listParameter;
        vector<AnimationGraphNode>      _listNode;     /**< 노드 목록입니다. */
        vector<AnimationGraphLink>      _listLink;     /**< 링크 목록입니다. */
        vector<AnimationBoneMaskDef>    _listBoneMask; /**< 본 마스크 목록입니다(XML "bone_masks"). 레이어가 이름으로 가리킵니다. */
        vector<AnimationGraphLayerDef>  _listLayer;    /**< 레이어 목록입니다(XML "layers"). 적은 순서대로 얹습니다. */
        vector<GraphCommentBox>         _listComment;  /**< 그래프 에디터의 주석 상자입니다(XML "comments", 선택 — 실행에는 쓰지 않는다). */
        /** @brief 진입 노드 이름입니다(루트 XML "entry"). 노드가 있으면 필수이고 있는 노드를 가리켜야 한다(언리얼 AnimGraph Entry · Godot AnimationTree start node 자리). */
        string _entryNode;
        string _baseID; /**< 부모 그래프의 에셋 id 입니다(XML "_base"). 목록은 펼친 값이고, 저장이 부모와 다른 칸만 쓴다. */
        /** @brief 이 에셋 종류입니다(등록은 `AnimationGraphAsset.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDef kAssetType{ "AnimationGraphAsset", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        /** @brief 빈 그래프를 만듭니다. */
        AnimationGraphAsset() = default;

        /** @brief 에셋 id 의 XML 을 읽습니다(낱개 파일 또는 팩). OS 경로는 받지 않습니다 — 디스크 파일은 `loadFromDiskFile` 입니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 디스크 파일의 XML 을 읽습니다. 에셋 id 로 풀지 않고 팩을 보지 않습니다(에디터 문서 · 도구 · 테스트용). */
        [[nodiscard]] bool loadFromDiskFile( const DiskPath& diskPath );
        /** @brief XML 파일을 씁니다. `_baseID` 가 있으면 차이만 쓰고, 차이로 같은 그래프가 나오지 않으면(칸을 형식 기본값으로 되돌렸다) 쓰지 않고 오류입니다(부모를 끊지 않는다). */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath ) const;
        /** @brief XML 본문을 파싱합니다. 루트가 `_base` 를 적었으면 부모를 합칩니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xml );
        /** @brief XML 본문을 만듭니다. */
        string toXML() const;
        /** @brief 노드 이름 목록을 채웁니다. */
        void collectNodeNames( vector<string>& outListName ) const;
        /** @brief id 로 노드를 찾습니다. */
        const AnimationGraphNode* findNode( uint32 nodeID ) const;
        /** @brief 이름으로 노드를 찾습니다. */
        const AnimationGraphNode* findNodeByName( string_view name ) const;
        /** @brief 진입 노드(`_entryNode` 이름의 노드)를 반환합니다. 노드가 없는 그래프면 nullptr 입니다. */
        const AnimationGraphNode* findEntryNode() const;
        /** @brief 조건 없는 첫 나가는 링크("끝나면 다음")입니다. 없으면 nullptr 입니다. */
        const AnimationGraphLink* findFinishLink( uint32 fromNodeID ) const;
        /** @brief 이름으로 본 마스크를 찾습니다. 없으면 nullptr 입니다. */
        const AnimationBoneMaskDef* findBoneMask( const hashed_string& name ) const;
        /** @brief 이름으로 레이어를 찾습니다. 없으면 nullptr 입니다. */
        const AnimationGraphLayerDef* findLayer( const hashed_string& name ) const;
        /** @brief 이름으로 파라미터 선언을 찾습니다. 없으면 nullptr 입니다. */
        const AnimationParameterEntry* findParameter( const hashed_string& name ) const;
        /** @brief 파라미터 @p name 이 선언에 없으면 @p kind 로 더합니다(기본값 0). 에디터가 이름을 쓰는 노드를 더할 때 부른다. 비었거나 이미 있으면 그대로입니다. */
        void declareParameter( const hashed_string& name, AnimationParameterKind kind );
        /**
         * @brief 그래프 안에서 이름으로 파라미터를 부르는 칸마다 @p fn 을 부릅니다(빈 칸도 부른다).
         * @details `fn( name, kind, otherKind, pUse, ownerName, ownerID )`. 칸은 @p kind 나 @p otherKind 를 받는다(전이 비교만 실수 · 불 둘 다 받는다).
         *          주인이 링크면 이름이 비고 id 가 링크 id 다. 로드의 선언 대조와 에디터의 이름 바꾸기 · 쓰임 세기가 이 목록 하나를 쓰므로 칸을 더하면 여기만 고친다.
         */
        template <typename TFn>
        void forEachParameterUse( TFn&& fn ) const
        {
            visitParameterUses( *this, fn );
        }
        /** @brief 칸의 이름을 고칠 수 있는 `forEachParameterUse` 입니다. */
        template <typename TFn>
        void forEachParameterUse( TFn&& fn )
        {
            visitParameterUses( *this, fn );
        }

    private:
        template <typename TGraph, typename TFn>
        static void visitParameterUses( TGraph& graph, TFn& fn )
        {
            constexpr AnimationParameterKind kFloat   = AnimationParameterKind::Float;
            constexpr AnimationParameterKind kBool    = AnimationParameterKind::Bool;
            constexpr AnimationParameterKind kTrigger = AnimationParameterKind::Trigger;
            for ( auto& link : graph._listLink )
            {
                if ( link._condition == AnimationConditionKind::Compare )
                    fn( link._parameter, kFloat, kBool, "link", string_view{}, link._id );
                else if ( link._condition == AnimationConditionKind::Trigger )
                    fn( link._parameter, kTrigger, kTrigger, "link", string_view{}, link._id );
            }
            for ( auto& node : graph._listNode )
            {
                const string_view nodeName( node._name.c_str() );
                if ( node.hasBlendSpace() )
                {
                    fn( node._blendSpace._parameterX, kFloat, kFloat, "blend space", nodeName, node._id );
                    fn( node._blendSpace._parameterY, kFloat, kFloat, "blend space", nodeName, node._id );
                }
                if ( node.hasPoseNode() == false )
                    continue;
                fn( node._poseNode._weightParameter, kFloat, kFloat, "pose node", nodeName, node._id );
                for ( auto& section : node._poseNode._listSection )
                {
                    fn( section._branchParameter, kBool, kBool, "montage section of", nodeName, node._id );
                }
            }
            for ( auto& layer : graph._listLayer )
            {
                fn( layer._weightParameter, kFloat, kFloat, "layer", layer._name.view(), 0u );
            }
        }

        /** @brief 글을 펼치고(`_base`) 읽습니다. 세 읽기 입구의 공통 단계입니다. @p sourceLabel 은 오류에 적는 이름입니다. 틀리면 그래프는 부르기 전 그대로입니다(`StagedRead::into`). */
        [[nodiscard]] bool parseText( string_view text, string_view sourceLabel, const AssetComposeContext& context );
        /** @brief "parameters" 를 읽습니다. 이름이 비거나 겹치면 @p context 에 오류를 적고 false 입니다. */
        [[nodiscard]] bool parseParameters( const XMLNode& root, ValidationContext& context );
        /** @brief 그래프 안에서 이름으로 부르는 파라미터가 선언에 있고 종류가 맞는지 봅니다. 아니면 @p context 에 오류를 적고 false 입니다. */
        [[nodiscard]] bool validateParameterUses( ValidationContext& context ) const;
        /** @brief 노드 id 가 겹치거나, 링크 id 가 겹치거나, 링크가 없는 노드를 가리키면 @p context 에 오류를 적고 false 입니다(차이 파일이 부모와 어긋난 것이 여기서 드러난다). */
        [[nodiscard]] bool validateGraphIDs( ValidationContext& context ) const;
        /** @brief 노드가 있는데 "entry" 가 비었거나, "entry" 가 없는 노드를 가리키면 @p context 에 오류를 적고 false 입니다. 들어오는 링크로 추정하지 않는다. */
        [[nodiscard]] bool validateEntryNode( ValidationContext& context ) const;
        /**
         * @brief 이미 파싱된 XML 루트에서 노드와 링크를 읽습니다. 모르는 조건 표기나 잘못된 블렌드 스페이스면 false 를 반환합니다.
         * @details 그래프 판정은 문맥 하나(출처 이름 @p sourceLabel)에 적고 읽기 끝에서 낸다.
         */
        [[nodiscard]] bool parseRoot( const XMLNode& root, ValidationContext& context );
        /** @brief "nodes" 의 노드를 읽어 목록에 더합니다. 깨진 노드는 @p context 에 오류를 적고 건너뛰며 false 를 돌려줍니다. */
        [[nodiscard]] bool loadNodes( const XMLNode& root, ValidationContext& context );
        /** @brief "comments" 의 주석 상자를 읽어 목록에 더합니다. id 가 1 미만이거나 겹치면 @p context 에 오류를 적고 false 를 돌려줍니다. */
        [[nodiscard]] bool parseComments( const XMLNode& root, ValidationContext& context );
        /** @brief "links" 의 링크를 읽어 목록에 더합니다. 깨진 링크는 @p context 에 오류를 적고 건너뛰며 false 를 돌려줍니다. */
        [[nodiscard]] bool parseLinks( const XMLNode& root, ValidationContext& context );
        /** @brief "bone_masks" 를 읽어 목록에 더합니다. 이름이 비거나 겹치거나 본문이 깨졌으면 @p context 에 오류를 적고 건너뛰며 false 를 돌려줍니다. */
        [[nodiscard]] bool parseBoneMasks( const XMLNode& root, ValidationContext& context );
        /** @brief "layers" 를 읽어 목록에 더합니다(`parseBoneMasks` 뒤에 부른다 — 마스크 이름을 확인한다). 깨진 레이어는 @p context 에 오류를 적고 건너뛰며 false 를 돌려줍니다. */
        [[nodiscard]] bool parseLayerDefs( const XMLNode& root, ValidationContext& context );
        /** @brief 노드의 "blend_space" 객체를 읽습니다. 잘못되었으면 @p context 에 오류를 적고 false 입니다. */
        [[nodiscard]] static bool parseBlendSpace( const XMLNode& blendSpaceXML, AnimationGraphNode& inoutNode, ValidationContext& context );
        /** @brief 노드의 "pose_node" 객체를 읽습니다. 모르는 종류면 @p context 에 오류를 적고 false 입니다. 종류가 요구하는 값은 종류의 계약이 알린다. */
        [[nodiscard]] static bool parsePoseNode( const XMLNode& poseNodeXML, AnimationGraphNode& inoutNode, ValidationContext& context );
        /** @brief "bone_masks" 와 "layers" 를 읽습니다. 이름이 비거나 겹치거나, 레이어가 없는 마스크를 가리키면 @p context 에 오류를 적고 false 입니다. */
        [[nodiscard]] bool parseLayers( const XMLNode& root, ValidationContext& context );
        /** @brief "bone_masks" 와 "layers" 를 씁니다. */
        void writeLayers( const XMLNode& root ) const;
        /** @brief 노드 하나(블렌드 스페이스 · 포즈 노드 포함)를 씁니다. */
        static void writeNode( const XMLNode& nodesXML, const AnimationGraphNode& node );
        /** @brief 링크 하나(조건 포함)를 씁니다. */
        static void writeLink( const XMLNode& linksXML, const AnimationGraphLink& link );
    };
} // namespace sw

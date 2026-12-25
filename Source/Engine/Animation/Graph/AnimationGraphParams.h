/**
 * @file AnimationGraphParams.h
 * @brief 애니메이션 그래프 파일(`*.animgraph.xml`)에서 런타임 형식과 모양이 달라 옮겨 담는 원소의 스키마입니다(`parameter` · `node` · `blend_space` · `sample` · `condition` · `trigger` · `bone_mask` · 본 마스크의 `entry`).
 *        모양이 같은 원소(`layer` · `pose_node` · 몽타주 `section` · `link` · `comment`)는 런타임 형식(`AnimationGraphAsset.h` · `GraphCommentBox`)이 PROPERTY 를 들고 바로 읽힌다.
 * @details 속성 이름 · 필수 · 범위 · 기본값은 여기 `PROPERTY` 가 정본이고, 읽기 · 쓰기는 카탈로그 · 행동 트리와 같은 `XMLFields::readProperties` · `writeProperties` 다
 *          (속성 이름은 칸 이름에서 앞의 `_` 와 불리언 `b` 를 뗀 것, 다르면 `Name =`). 열거 값은 열거자 이름 그대로다(`op="GreaterEqual"`).
 *          칸 사이의 의미(블렌드 스페이스와 포즈 노드를 함께 적음, 레이어가 없는 마스크를 가리킴, inertialization 의 반감기)는 `AnimationGraphAsset` 이 본다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Data/Asset/AssetRef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 그래프 파일 루트(`<AnimationGraphAsset>`)입니다. 진입 노드는 칸으로 읽고, 받는 자식 원소는 칸으로 선언한다 — 목록마다 `AnimationGraphAsset` 이 손으로 읽는다.
     */
    REFLECT()
    struct SW_API AnimationGraphRootParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _entry{};
        PROPERTY( HandRead )
        vector<string> _parameters{};
        PROPERTY( HandRead )
        vector<string> _nodes{};
        PROPERTY( HandRead )
        vector<string> _links{};
        PROPERTY( HandRead, Name = "bone_masks" )
        vector<string> _boneMasks{};
        PROPERTY( HandRead )
        vector<string> _layers{};
        PROPERTY( HandRead )
        vector<string> _comments{};
    };

    /** @brief `<parameters><parameter>` 입니다(`AnimationParameterEntry`). `value` 는 기본값이고 불 · 트리거는 0 · 1 이다. */
    REFLECT()
    struct SW_API AnimationGraphParameterParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Required )
        AnimationParameterKind _kind{ AnimationParameterKind::Float };
        PROPERTY()
        float32 _value{ 0.0f };
    };

    /** @brief `<blend_space><samples><sample>` 입니다. 적지 않은 축은 0 이다. */
    REFLECT()
    struct SW_API AnimationGraphSampleParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _clip{};
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _y{ 0.0f };
    };

    /**
     * @brief `<blend_space>` 입니다. `y` 를 적지 않으면 1D 다.
     * @details 축 범위(`min_x` · `max_x`, 2D 면 `min_y` · `max_y`)는 언리얼 BlendParameter Min/Max · Godot min_space/max_space 처럼 에셋이 정한다.
     *          파라미터를 이 범위로 가두고 삼각분할을 이 범위로 정규화한다. x 범위는 필수, y 범위는 2D 에서 최댓값 > 최솟값이어야 한다(`AnimationGraphAsset`).
     */
    REFLECT()
    struct SW_API AnimationGraphBlendSpaceParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _x{};
        PROPERTY()
        hashed_string _y{};
        PROPERTY( Required, Name = "min_x" )
        float32 _minX{ 0.0f };
        PROPERTY( Required, Name = "max_x" )
        float32 _maxX{ 0.0f };
        PROPERTY( Name = "min_y" )
        float32 _minY{ 0.0f };
        PROPERTY( Name = "max_y" )
        float32 _maxY{ 0.0f };
        PROPERTY()
        AnimationBlendSpaceNotifyMode _notify{ AnimationBlendSpaceNotifyMode::All };
        PROPERTY( HandRead, Name = "samples" )
        vector<AnimationGraphSampleParams> _listSample{};
    };

    /** @brief `<node>` 입니다. */
    REFLECT()
    struct SW_API AnimationGraphNodeParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        uint32 _id{ 0 };
        PROPERTY()
        string _name{};
        PROPERTY()
        float32 _x{ 40.0f };
        PROPERTY()
        float32 _y{ 40.0f };
        PROPERTY( Name = "sync_group" )
        hashed_string _syncGroup{};
        /** @brief 블렌드 스페이스 상태가 모든 표본을 섞는 가장 높은 LOD 등급입니다. 넘으면 가장 무거운 표본 하나로 접는다(비면 항상 섞는다, 블렌드 스페이스 상태만). */
        PROPERTY( Name = "max_lod", Min = 0 )
        optional<int32> _maxLod{};
        /** @brief 적었을 때만 클립의 반복 설정을 덮는다(`AnimationGraphNode::_loopMode`). PingPong 은 로드가 거절한다. */
        PROPERTY()
        optional<LoopMode> _loopMode{};
        PROPERTY( HandRead, Name = "blend_space" )
        AnimationGraphBlendSpaceParams _blendSpace{};
        PROPERTY( HandRead, Name = "pose_node" )
        AnimationGraphPoseNodeDef _poseNode{};
    };

    /** @brief `<link><condition>` 입니다. */
    REFLECT()
    struct SW_API AnimationGraphConditionParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _param{};
        PROPERTY( Required )
        CompareOp _op{ CompareOp::Equal };
        PROPERTY()
        float32 _value{ 0.0f };
    };

    /** @brief `<link><trigger>` 입니다. 트리거 파라미터가 켜지면 넘어가고 끈다. */
    REFLECT()
    struct SW_API AnimationGraphTriggerParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _param{};
    };

    /** @brief `<link>` 의 자식 원소 이름입니다. 둘 중 하나만 적는다 — `AnimationGraphAsset` 이 읽어 `AnimationStateTransition` 의 조건 칸으로 옮긴다. */
    REFLECT()
    struct SW_API AnimationGraphLinkShape
    {
        REFLECT_BODY();

        PROPERTY( HandRead )
        AnimationGraphConditionParams _condition{};
        PROPERTY( HandRead )
        AnimationGraphTriggerParams _trigger{};
    };

    /** @brief `<bone_masks><bone_mask>` 입니다. 본문은 프리셋 파일(`file`)이나 바로 적은 자식(기반의 `<roots>` · `<bones>` — `AnimationBoneMaskDef::parseObject`) 중 하나다. */
    REFLECT()
    struct SW_API AnimationGraphBoneMaskParams : public AnimationBoneMaskRootParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        AssetRef<AnimationBoneMaskDef> _file;
    };

    /** @brief 본 마스크의 `<roots>` · `<bones>` 아래 `<entry>` 입니다(그래프 안에 적은 마스크와 프리셋 파일 `*.bonemask.xml` 이 같다). */
    REFLECT()
    struct SW_API AnimationBoneMaskEntryParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _bone{};
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _weight{ 0.0f };
    };

    /** @brief 목록 원소 안에 되풀이하는 줄 원소의 이름입니다(`<nodes>` 의 `<node>` …). 목록마다 그 이름의 줄만 받는다 — 값은 줄 형식(위 구조체)으로 읽고 이 칸은 비어 있다. */
    REFLECT()
    struct SW_API AnimationGraphRowShape
    {
        REFLECT_BODY();

        PROPERTY( HandRead )
        vector<AnimationGraphParameterParams> _parameter{};
        PROPERTY( HandRead )
        vector<AnimationGraphNodeParams> _node{};
        PROPERTY( HandRead )
        vector<AnimationGraphSampleParams> _sample{};
        PROPERTY( HandRead )
        vector<AnimationMontageSection> _section{};
        PROPERTY( HandRead )
        vector<AnimationStateTransition> _link{};
        PROPERTY( HandRead )
        vector<GraphCommentBox> _comment{};
        PROPERTY( HandRead, Name = "bone_mask" )
        vector<AnimationGraphBoneMaskParams> _boneMask{};
        PROPERTY( HandRead )
        vector<AnimationGraphLayerDef> _layer{};
        PROPERTY( HandRead )
        vector<AnimationBoneMaskEntryParams> _entry{}; ///< `<roots>` · `<bones>` 의 줄
    };
} // namespace sw

/**
 * @file BehaviorTreeNodeData.h
 * @brief 행동 트리 데이터 파일(`*.bt.xml`)의 노드 칸입니다 — 노드 종류마다 파일에 적을 수 있는 칸의 스키마(`Behavior*Fields`)와, 읽은 노드 하나(`BehaviorTreeNodeData`).
 *          노드 종류(`BehaviorNodeType`)와 그 분류도 여기 있다. 종류의 값이 칸 구조체를 가리킨다.
 * @details 언리얼 BT 의 노드 클래스가 저마다 UPROPERTY 를 가지는 것과 같은 모양이다. 종류마다 받는 속성 · 필수 · 범위 · 기본값은 스키마 구조체의 `PROPERTY` 가 정본이고,
 *          읽기 · 쓰기는 카탈로그와 같은 `XMLFields::readProperties` · `writeProperties` 다. 모든 종류의 칸을 모은 고정 구조체를 두지 않는다 — 노드는 자기 종류의 스키마 값 하나와, 작업이면 그 동작의 칸을 든다.
 *          편집기는 이 값을 리플렉션 그리드로 그리므로 칸을 더해도 패널을 고치지 않는다. 런타임 로더(`BehaviorTreeAsset`)와 에디터 모델(`BehaviorTreeEditModel`)이 같은 읽기 · 쓰기(`BehaviorTreeXML`)를 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Reflection/InstancedStruct.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BehaviorTreeAsset;

    /**
     * @brief 자식 규칙으로 가른 노드 종류의 분류입니다(`BehaviorTree::getCategory`). 이름은 에디터 노드 목록의 분류 글이고, 글(`EnumNameCache::getEnumText`)은 자식 수 규칙을 어긴 노드에 보인다.
     *        색은 에디터 노드 머리의 색이고, 값은 받는 자식 수(`BehaviorTree::isChildCountValid`)다.
     */
    ENUM( Data = "BehaviorChildCountRange" )
    enum class BehaviorNodeCategory : uint8
    {
        Composite ENUMERATOR( Text = "A composite needs at least one child", Color = "Signal.Info", Data = { 1, static_cast<size_t>( -1 ) } ) = 0, ///< 자식 하나 이상(선택 · 순서)
        Decorator ENUMERATOR( Text = "A decorator needs exactly one child", Color = "Base.Accent", Data = { 1, 1 } ),                              ///< 자식 정확히 하나
        Leaf      ENUMERATOR( Text = "A leaf node cannot have child nodes", Color = "Signal.Warning", Data = { 0, 0 } ),                           ///< 자식 없음(작업 · 조건 · 대기 · 이동 · 하위 트리)
        Count
    };

    /** @brief 노드가 받는 자식 수의 범위입니다(두 끝 포함). */
    struct BehaviorChildCountRange
    {
        size_t _min;
        size_t _max;
    };

    /**
     * @brief 블랙보드 조건의 결과가 바뀔 때 무엇을 멈출지 정합니다. 언리얼의 Observer Aborts 에 해당합니다.
     * @details `Self` 는 이 가지가 도는 중에 조건이 거짓이 되면 가지를 멈춘다.
     *          `LowerPriority` 는 이 가지보다 뒤(우선순위가 낮은) 가지가 도는 중에 조건이 참이 되면 그 가지를 멈추고 처음부터 다시 고른다.
     *          노드는 우선순위 순서(깊이 우선)로 더하므로, `add*` 를 부르는 순서가 곧 우선순위이다.
     */
    ENUM()
    enum class BehaviorAbortMode : uint8
    {
        None = 0,
        Self,
        LowerPriority,
        Both,
    };

    /** @brief `Selector` 의 칸입니다. */
    REFLECT()
    struct SW_GAME_API BehaviorSelectorParams
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Re-check higher priority children every tick" )
        bool _bReactive{ false };
    };

    /** @brief `Repeat` 의 칸입니다. */
    REFLECT()
    struct SW_GAME_API BehaviorRepeatParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0, Tooltip = "Runs of the child; 0 repeats until it fails" )
        int32 _count{ 0 };
    };

    /** @brief `duration` 하나로 정하는 종류(`Cooldown` · `TimeLimit` · `Wait`)입니다. */
    REFLECT()
    struct SW_GAME_API BehaviorTimedParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0, Tooltip = "Seconds of a Cooldown, TimeLimit or Wait", Units = s )
        Duration _duration{ Duration::fromSeconds( 1 ) };
    };

    /** @brief `BlackboardCondition`(조건 데코레이터)의 칸입니다. 식은 공통 조건 · 동작입니다(`hasBlackboard(Threat)`, `blackboard(Hp) < 5 && flag(alarm)`). */
    REFLECT()
    struct SW_GAME_API BehaviorConditionDecoratorParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Condition expression that guards the child" )
        string _test{};
        PROPERTY( Tooltip = "What stops when the result changes" )
        BehaviorAbortMode _abort{ BehaviorAbortMode::None };
    };

    /** @brief `Condition`(조건 잎)의 칸입니다. */
    REFLECT()
    struct SW_GAME_API BehaviorConditionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Condition expression" )
        string _test{};
    };

    /** @brief `Action` 의 칸입니다. 나머지 속성은 그 동작의 칸입니다(`ActionRegistry`). */
    REFLECT()
    struct SW_GAME_API BehaviorActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Registered action name" )
        string _task{};
    };

    /** @brief `MoveTo` 의 칸입니다. */
    REFLECT()
    struct SW_GAME_API BehaviorMoveToParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Blackboard key of the destination" )
        string _key{};
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Distance the goal must move before a new path is asked" )
        float32 _repathDistance{ 0.5f };
    };

    /** @brief `SubTree` 의 칸입니다. 둘 중 정확히 하나를 적습니다. */
    REFLECT()
    struct SW_GAME_API BehaviorSubTreeParams
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Tree file expanded here when the tree is read" )
        AssetRef<BehaviorTreeAsset> _tree;
        PROPERTY( Tooltip = "Slot name the user of the tree fills (BehaviorTreeRunner::setSlotTree)" )
        string _slot{};

        /** @brief .cpp 에 두어 이 헤더가 `BehaviorTreeAsset` 을 앞선 선언으로만 안다(그 헤더가 이 칸들을 쓴다). */
        BehaviorSubTreeParams();
    };

    /**
     * @brief 노드 종류입니다. 이름이 데이터 파일의 노드 원소 이름이다(`BehaviorTreeXML`). 값은 분류와, 데이터 파일에서 그 종류가 읽고 쓰는 칸 구조체다(`BehaviorNodeTypeInfo`).
     * @details 분류(`BehaviorTree::getCategory`) · 칸 구조체(`BehaviorTreeXML`) · 시간 칸을 쓰는 종류(`BehaviorTree::addTimedNode`)가 여기서 나온다 — 종류를 더하면 여기 한 줄이고,
     *          그 종류가 틱마다 하는 일(`BehaviorTreeRunner::tickNode`)과 읽은 칸으로 노드를 짓는 일(`BehaviorTreeAsset.cpp` 의 `BehaviorTreeReader::addNode`)은 각자의 갈래에 적는다.
     */
    ENUM( Data = "BehaviorNodeTypeInfo" )
    enum class BehaviorNodeType : uint8
    {
        Selector            ENUMERATOR( Data = { BehaviorNodeCategory::Composite, &InstancedStructOps::of<BehaviorSelectorParams> } ) = 0,       ///< 자식을 차례로 돌린다. 하나가 성공하면 성공
        Sequence            ENUMERATOR( Data = { BehaviorNodeCategory::Composite, &InstancedStructOps::of<EmptyParams> } ),                      ///< 자식을 차례로 돌린다. 하나가 실패하면 실패
        Inverter            ENUMERATOR( Data = { BehaviorNodeCategory::Decorator, &InstancedStructOps::of<EmptyParams> } ),                      ///< 자식의 성공과 실패를 뒤집는다
        ForceSuccess        ENUMERATOR( Data = { BehaviorNodeCategory::Decorator, &InstancedStructOps::of<EmptyParams> } ),                      ///< 끝나면 늘 성공
        Repeat              ENUMERATOR( Data = { BehaviorNodeCategory::Decorator, &InstancedStructOps::of<BehaviorRepeatParams> } ),             ///< 자식을 `_count` 번 돌린다(0 이면 실패할 때까지). 한 틱에 한 번만 돌린다
        Cooldown            ENUMERATOR( Data = { BehaviorNodeCategory::Decorator, &InstancedStructOps::of<BehaviorTimedParams> } ),              ///< 끝난 뒤 `_duration` 동안은 실패
        TimeLimit           ENUMERATOR( Data = { BehaviorNodeCategory::Decorator, &InstancedStructOps::of<BehaviorTimedParams> } ),              ///< `_duration` 안에 안 끝나면 중단하고 실패
        BlackboardCondition ENUMERATOR( Data = { BehaviorNodeCategory::Decorator, &InstancedStructOps::of<BehaviorConditionDecoratorParams> } ), ///< 블랙보드 값이 조건에 맞을 때만 자식을 돌린다
        Action              ENUMERATOR( Data = { BehaviorNodeCategory::Leaf, &InstancedStructOps::of<BehaviorActionParams> } ),                  ///< 작업 함수
        Condition           ENUMERATOR( Data = { BehaviorNodeCategory::Leaf, &InstancedStructOps::of<BehaviorConditionParams> } ),               ///< 조건 함수(성공 또는 실패)
        Wait                ENUMERATOR( Data = { BehaviorNodeCategory::Leaf, &InstancedStructOps::of<BehaviorTimedParams> } ),                   ///< `_duration` 기다린다
        MoveTo              ENUMERATOR( Data = { BehaviorNodeCategory::Leaf, &InstancedStructOps::of<BehaviorMoveToParams> } ),                  ///< 블랙보드 벡터 `_key` 로 러너의 `INavMover` 를 보낸다. 닿으면 성공, 경로가 없으면 실패
        SubTree             ENUMERATOR( Data = { BehaviorNodeCategory::Leaf, &InstancedStructOps::of<BehaviorSubTreeParams> } ),                 ///< 데이터의 `<SubTree slot="…"/>`: 쓰는 쪽이 채운 트리를 돌린다(언리얼 Run Behavior Dynamic). `<SubTree tree="…"/>` 는 읽을 때 펼쳐 실행에는 없다
        Count
    };

    /** @brief 노드 종류의 분류와, 그 종류의 칸 구조체를 다루는 함수 표입니다. */
    struct BehaviorNodeTypeInfo
    {
        BehaviorNodeCategory _category;
        const InstancedStructOps& ( *_pGetParamsOps )();
    };

    /** @brief 노드 하나의 칸입니다. `_params` 는 종류의 스키마 값이고, `_actionParams` 는 작업의 동작 칸입니다. */
    struct SW_GAME_API BehaviorTreeNodeData
    {
        string                        _inheritID{}; ///< 파일의 `id`. `_base` 트리에서 이 노드를 짚는 열쇠(`InheritKey`)
        string                        _name{};      ///< 표시 이름. 비면 종류 이름이다
        InstancedStruct               _params{};
        InstancedStruct               _actionParams{};
        ExtraAttributeList<NamedText> _listRawParam{};
        BehaviorNodeType              _type{ BehaviorNodeType::Sequence };
    };
} // namespace sw

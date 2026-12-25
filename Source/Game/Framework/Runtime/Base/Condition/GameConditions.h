/**
 * @file GameConditions.h
 * @brief 게임플레이 문맥의 칸과, 어느 실행기든 쓸 수 있는 기본 조건 · 동작입니다. 조건 `flag` · `tag` · `chance` · `bodyShape` · `bodyType`, 동작 `flag.set` · `flag.add` · `event` 를 등록합니다.
 * @details 행동 트리 · 스케줄 · 대화 · 장착 · 외형이 같은 이름을 쓴다. 칸이 없으면 조건은 거짓(값은 0), 동작은 실패다 — 실행기는 아는 칸만 채운다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameFlags;
    class GameObject;
    class GameObjectManager;
    class TagContainer;
    struct ActionContext;

    /** @brief 조건이 읽는 월드 플래그입니다. */
    struct GameFlagsContextKey
    {
        using Type                      = const GameFlags;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "FLAG" );
    };

    /** @brief 동작이 쓰는 월드 플래그입니다. 읽기 칸과 나눈 것은 스케줄처럼 읽기만 빌린 실행기가 있어서입니다. */
    struct GameFlagsWriteContextKey
    {
        using Type                      = GameFlags;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "FLGW" );
    };

    /** @brief 조건을 묻는 주체의 태그입니다(NPC · 캐릭터). */
    struct SubjectTagsSlot
    {
        using Type                      = const TagContainer;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "TGSB" );
    };

    /** @brief 세계 태그입니다(축제 중 · 경보). */
    struct WorldTagsSlot
    {
        using Type                      = const TagContainer;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "TGWD" );
    };

    /** @brief 주체의 체형입니다(`bodyShape`). */
    struct BodyShapeContextKey
    {
        using Type                      = const hashed_string;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "BSHP" );
    };

    /** @brief 주체의 몸 종류입니다(`bodyType`). */
    struct BodyTypeContextKey
    {
        using Type                      = const hashed_string;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "BTYP" );
    };

    /**
     * @brief 동작이 손댈 오브젝트입니다(이펙트를 걸 대상 · 파괴할 물체 · 옮길 개체). 지역 효과가 대상 역할(들어온 개체 · 탈것 · 탑승자 · 근처)마다 채운다.
     * @details 실행기가 채우지 않으면 오브젝트를 다루는 동작(`ability.*` · `health.kill` · `object.*`)은 실패다 — 대화 · 행동 트리도 대상을 채우면 같은 이름을 쓴다.
     */
    struct ActionTargetContextKey
    {
        using Type                      = GameObject;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "ATGT" );
    };

    /** @brief 동작을 부른 길(출처)입니다. 동작이 건 이펙트에 실려(`volume:<이름>` · `surface:<종류>`) Ability 디버거가 보이고, 이탈이 그 길의 것만 지운다. */
    struct ActionSource
    {
        hashed_string    _name{};   ///< 건 길 이름
        GameObjectHandle _object{}; ///< 건 오브젝트(영역 · 표면 바디). 없으면 무효
    };

    struct ActionSourceContextKey
    {
        using Type                      = const ActionSource;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "ASRC" );
    };

    /**
     * @class ActionValues
     * @brief 동작이 이름으로 읽는 수 몇 개입니다(실행기가 그 순간 계산한 값 — 지역 모듈의 식 `20 * (1 - zoneAttribute(Target, FireResist))`). 고정 칸이라 할당이 없습니다.
     * @details 동작 칸은 글이라 식을 담지 못한다 — 실행기가 식을 대상마다 평가해 이름으로 넣고, 동작은 `value=damage` 처럼 이름으로 꺼낸다(언리얼 SetByCaller 의 자리).
     */
    class SW_GAME_API ActionValues
    {
    public:
        static constexpr uint32 kCapacity = 8; ///< 모듈 하나가 내는 값은 한 자릿수다

        /** @brief @p name 의 값을 정합니다. 칸이 다 찼으면 false 입니다. */
        [[nodiscard]] bool set( const hashed_string& name, float32 value );
        /** @brief @p name 의 값입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<float32> find( const hashed_string& name ) const;
        uint32                          getCount() const { return _count; }

    private:
        hashed_string _arrName[kCapacity]{};
        float32       _arrValue[kCapacity]{};
        uint32        _count{ 0 };
    };

    struct ActionValuesContextKey
    {
        using Type                      = const ActionValues;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "AVAL" );
    };

    /** @brief 태그 하나를 받는 조건의 칸입니다(`tag(Quest.Done)`). 주체나 세계가 그 태그(하위 태그 포함)를 가지면 참입니다. */
    REFLECT()
    struct SW_GAME_API ConditionTagParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        TagID _tag{};
    };

    /** @brief 플래그 하나를 받는 조건의 칸입니다(`flag(hasKey)`, 그냥 이름 `hasKey`). 칸이 `FlagName` 이라 선언 표에 없는 이름은 실행기의 이름 표와 상관없이 컴파일 오류다. */
    REFLECT()
    struct SW_GAME_API ConditionFlagParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        FlagName _flag{};
    };

    // 동작 칸 이름은 행동 트리 노드의 속성(`id` · `name` · `task`)과 겹치지 않게 짓는다 — 칸이 곧 그 노드의 XML 속성이다.

    /** @brief `flag.set` 의 칸입니다. 값 0 은 지우기입니다(`GameFlags` 규칙). */
    REFLECT()
    struct SW_GAME_API GameFlagSetParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Flag name" )
        FlagName _flag{};
        PROPERTY( Tooltip = "Value; 0 clears the flag" )
        int32 _value{ 1 };
    };

    /** @brief `flag.add` 의 칸입니다. */
    REFLECT()
    struct SW_GAME_API GameFlagAddParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Flag name" )
        FlagName _flag{};
        PROPERTY( Tooltip = "Amount to add" )
        int32 _delta{ 1 };
    };

    /** @brief `event` 의 칸입니다. 실행기의 알림(대화의 `registerDialogueEvent`)으로만 나가고 세계를 바꾸지 않습니다. */
    REFLECT()
    struct SW_GAME_API GameEventParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Name the game listens for" )
        hashed_string _event{};
    };

    /**
     * @struct GameConditions
     * @brief 실행기가 공통으로 쓰는 도우미입니다.
     */
    struct SW_GAME_API GameConditions
    {
        /** @brief 확률 조건의 씨앗을 만듭니다. 같은 두 값이면 같은 씨앗입니다. 스케줄은 (날, 키), 행동 트리 · 대화는 (진행 번호, 노드)를 넘깁니다. */
        [[nodiscard]] static uint32 makeSeed( int32 first, int32 second );
        /**
         * @brief 서버만 하는 동작(저장 · 연출 · 대화 · 날씨 · 퀘스트)이 바꿀 월드입니다. 대상 칸이 비었거나 이 월드가 클라이언트면 nullptr 이고, 동작은 실패를 돌려준다.
         * @details 판정 자리는 동작이 스스로 본다(언리얼 GameplayAbility `NetExecutionPolicy` ServerOnly 자리). 월드는 대상 칸(들어온 활성자)으로 안다.
         */
        [[nodiscard]] static GameObjectManager* findServerWorld( const ActionContext& context );
    };
} // namespace sw

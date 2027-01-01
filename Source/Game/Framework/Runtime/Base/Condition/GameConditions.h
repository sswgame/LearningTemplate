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

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FlagName;
    class GameFlags;
    class GameObject;
    class GameObjectManager;
    class GameplayContext;
    class TagContainer;
    struct IGameFlagsOwner;

    /** @brief 조건이 읽는 월드 플래그입니다. 자기 표를 든 실행기는 그 표를 넣고(`GameFlags::makeContext`, 채울 문맥이 따로 있으면 칸에 바로), 씬의 플래그는 `GameConditions::fillFlags` 가 채운다. */
    struct GameFlagsContextKey
    {
        using Type                      = const GameFlags;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "FLAG" );
    };

    /** @brief 동작이 쓰는 월드 플래그입니다. 이 칸이 없으면 어느 범위의 플래그도 쓰지 못한다(읽기만 빌린 스케줄 · 넷 클라이언트의 월드). */
    struct GameFlagsWriteContextKey
    {
        using Type                      = GameFlags;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "FLGW" );
    };

    /** @brief 파티 · 플레이어 몫의 플래그를 찾을 소유자입니다. 없으면 플래그를 `GameFlagsContextKey` 의 표에서 바로 읽는다. */
    struct FlagOwnerContextKey
    {
        using Type                      = IGameFlagsOwner;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "FLOW" );
    };

    /** @brief 파티 · 플레이어 몫의 플래그가 누구의 것인지입니다(폰이나 조종자 오브젝트). 없으면 월드 플래그만 읽고 쓴다. */
    struct FlagSubjectContextKey
    {
        using Type                      = const GameObject;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "FLSB" );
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

    // 동작 칸 이름은 행동 트리 노드의 속성(`id` · `name` · `task`)과 겹치지 않게 짓는다 — 칸이 곧 그 노드의 XML 속성이다.

    /**
     * @struct GameConditions
     * @brief 실행기가 공통으로 쓰는 도우미입니다.
     */
    struct SW_GAME_API GameConditions
    {
        /** @brief 확률 조건의 씨앗을 만듭니다. 같은 두 값이면 같은 씨앗입니다. 스케줄은 (날, 키), 행동 트리 · 대화는 (진행 번호, 노드)를 넘깁니다. */
        [[nodiscard]] static uint32 makeSeed( int32 first, int32 second );

        /** @brief 씬 @p pManager 의 플래그를 읽는 칸을 채웁니다. 파티 · 플레이어 플래그는 @p pSubject(없으면 월드 플래그만)의 몫이고, 문맥보다 오래 살아야 합니다. */
        static void fillFlags( const GameObjectManager* pManager, const GameObject* pSubject, GameplayContext& outContext );
        /** @brief `fillFlags` 에 쓰는 칸을 더합니다. 넷 클라이언트의 월드면 쓰는 칸을 비워 `flag.set` · `flag.add` 가 실패합니다(플래그는 서버가 정한다). */
        static void fillWritableFlags( const GameObjectManager* pManager, const GameObject* pSubject, GameplayContext& outContext );
        /** @brief @p flag 를 읽을 표입니다. 문맥에 플래그가 없거나 주체의 몫이 없으면(플레이어가 아니다) nullptr 이고, 주체 없이 파티 · 플레이어 플래그를 물으면 오류(`GameConditions.FlagWithoutSubject`)도 남깁니다. */
        [[nodiscard]] static const GameFlags* findFlags( const GameplayContext& context, const FlagName& flag );
        /** @brief @p flag 를 쓸 표입니다. 쓸 수 없는 문맥이거나 주체의 몫이 없으면 nullptr 입니다. 주체가 없을 때의 오류는 `findFlags` 와 같습니다. */
        [[nodiscard]] static GameFlags* findWritableFlags( const GameplayContext& context, const FlagName& flag );
    };
} // namespace sw

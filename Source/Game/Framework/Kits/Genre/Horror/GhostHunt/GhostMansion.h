/**
 * @file GhostMansion.h
 * @brief 저택을 구현합니다. 방 그래프(기반 `AreaGraph`) 위에서 방에 들어가면 그 방의 유령이 나오고, 모두 잡으면 불이 켜지며(플래그) 열쇠를 주고, 열쇠로 문을 엽니다.
 *        가구를 빨아들이거나 흔들면 숨은 동전과 보물(기반 `LootTable`)이 나오고, 가구에 숨은 부(Boo)는 들키면 시간 안에 잡지 못할 때 옆 방으로 달아나 숨습니다.
 * @details 가구의 전리품은 시드와 가구 id 로 굴리므로 뒤지는 순서와 상관없이 같은 결과가 나온다. 부가 달아날 방과 가구도 시드 난수라서 되풀이할 수 있다.
 *          그래프, 플래그, 전리품 테이블, 카탈로그는 빌려 쓰므로 저택보다 오래 살아야 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/GhostEncounter.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class GhostSearchMode : uint8;

    class Archive;
    class AreaGraph;
    class GameFlags;
    class GhostCatalog;
    class Inventory;
    class ItemStackList;
    class LootCatalog;
    class Wallet;

    /** @brief 열쇠 문의 결과입니다. */
    ENUM()
    enum class GhostDoorResult : uint8
    {
        Opened = 0,
        AlreadyOpen,
        NeedKey,
        UnknownDoor,     ///< 그런 문이 없거나 다이얼 자물쇠다(저택에는 다이얼을 맞추는 자리가 없다)
        ConditionNotMet, ///< 문의 조건식(`requires`)이 거짓이다
    };

    /** @brief 가구 뒤지기의 결과입니다. */
    ENUM()
    enum class GhostSearchResult : uint8
    {
        Found = 0, ///< 전리품을 굴렸다(빈 결과일 수도 있다. "없음" 가중치)
        AlreadySearched,
        WrongMode, ///< 그 방법으로는 뒤질 수 없는 가구이다
        WrongRoom, ///< 지금 있는 방의 가구가 아니다
        BooFound,  ///< 부가 튀어나왔다(전리품은 다음에 나온다)
        UnknownFurniture,
    };

    /** @brief 부의 상태입니다. */
    ENUM()
    enum class HidingGhostState : uint8
    {
        Hiding = 0, ///< 가구 속에 있다(가구가 없는 방이면 방 어딘가에 있고, 그 방에 들어가면 나온다)
        Revealed,   ///< 들켰다. `_escapeTime` 안에 잡아야 한다
        Caught,
    };

    /** @brief 부 하나의 지금 상태입니다. 저택의 상태 칸(`GhostMansion::_listHidingGhost`) 원소로 실린다. */
    REFLECT()
    struct SW_KIT_API HidingGhostInstance
    {
        REFLECT_BODY();
        PROPERTY()
        hashed_string _room{};
        PROPERTY()
        hashed_string _furniture{};
        PROPERTY( Min = 0 )
        float32 _hp{ 0.0f };
        PROPERTY()
        Countdown _timer{};
        PROPERTY()
        HidingGhostState _state{ HidingGhostState::Hiding };
    };

    /** @brief 밝히지 못한 방에서 잡아 동전을 준 유령 하나입니다. 저택의 상태 칸(`GhostMansion::_listCaughtRoomGhost`) 원소로 실린다. */
    REFLECT()
    struct SW_KIT_API CaughtRoomGhost
    {
        REFLECT_BODY();
        PROPERTY()
        hashed_string _room{};
        PROPERTY()
        hashed_string _ghost{}; ///< 유령 정의 id 다. 같은 정의는 동전 · 행동이 같아 방의 몇 번째 자리였는지는 싣지 않는다
    };

    /** @brief 저택 이벤트의 종류입니다. */
    ENUM()
    enum class GhostMansionEventType : uint8
    {
        RoomLit = 0, ///< `_id` 는 방이다
        KeyAwarded,  ///< `_id` 는 열쇠이다
        DoorOpened,  ///< `_id` 는 문이다
        BooRevealed, ///< `_id` 는 부이다
        BooEscaped,  ///< `_id` 는 부이고 `_room` 은 달아난 방이다
        BooCaught,
        CoinsCollected, ///< `_count` 는 잡은 유령이 떨어뜨린 동전이다
        Count,
    };

    /** @brief 저택 이벤트 하나입니다. */
    struct GhostMansionEvent
    {
        hashed_string         _id{};
        hashed_string         _room{};
        int32                 _count{ 0 };
        GhostMansionEventType _type{ GhostMansionEventType::RoomLit };
    };

    /**
     * @class GhostMansion
     * @brief 저택 한 채의 진행을 관리합니다. 지금 방의 싸움은 `getEncounter` 로 손전등과 청소기를 씁니다.
     */
    REFLECT( Abstract )
    class SW_KIT_API GhostMansion
    {
    public:
        REFLECT_BODY();

        /**
         * @brief 새 판을 엽니다. 카탈로그, 전리품 표, 방 그래프, 플래그(밝힌 방 · 연 문), 플레이어 가방(열쇠), 지갑(동전)을 빌리며 모두 저택보다 오래 살아야 합니다.
         * @return 시드가 0 이면 오류를 남기고 nullopt 입니다(`GhostEncounter::make`).
         */
        [[nodiscard]] static optional<GhostMansion> make( const GhostCatalog& catalog, const LootCatalog& loot, AreaGraph& areaGraph, GameFlags& flags, Inventory& inventory, Wallet& wallet, uint32 seed );

        /** @brief 방에 들어갑니다. 불이 꺼진 방이면 앞서 잡지 않은 그 방의 유령이 숨은 채로 나옵니다. 나온 유령 수를 반환하고, 없는 방이면 -1 입니다. */
        int32 enterRoom( const hashed_string& roomID );
        /** @brief 시간을 진행합니다. 싸움, 잡은 유령 세기, 불 켜기, 들킨 부의 탈출 시간을 처리합니다. */
        void update( GameSeconds frameTime );
        /** @brief 열쇠 문을 엽니다(열쇠 하나를 씁니다). */
        GhostDoorResult unlockDoor( const hashed_string& doorID );
        /** @brief 가구를 뒤집니다. 한 가구는 한 번만 전리품을 주며, 나온 아이템은 @p outLoot 에, 통화 줄은 빌린 지갑에 더합니다. */
        GhostSearchResult searchFurniture( const hashed_string& furnitureID, GhostSearchMode mode, ItemStackList& outLoot );
        /** @brief 지금 방의 작업대 @p furnitureID 에서 청소기의 다음 단계를 삽니다. 작업대가 아니거나 마지막 단계이거나 동전이 모자라면 false 입니다. */
        [[nodiscard]] bool upgradeVacuum( const hashed_string& furnitureID );
        /** @brief 들킨 부에게 피해를 줍니다(청소기). 이번에 잡혔으면 true 를 반환합니다. */
        bool damageHidingGhost( const hashed_string& booID, float32 amount );
        /** @brief 쌓인 이벤트를 @p outListEvent 뒤에 붙이고 비웁니다. */
        void pollEvents( vector<GhostMansionEvent>& outListEvent );
        /** @brief 지금 방 싸움의 이벤트(나타남, 공격, 잡힘 등)를 꺼내 갑니다. 저택이 `update` 에서 싸움 이벤트를 받아 잡은 수를 세므로, 게임은 여기서 받아야 합니다. */
        void pollGhostEvents( vector<GhostEvent>& outListEvent );

        /**
         * @brief 싸움(`GhostEncounter`), 난수, 부(방, 가구, 체력, 시간, 상태), 뒤진 가구, 지금 방, 시드를 씁니다.
         *        카탈로그, 빌린 방 그래프, 열쇠 가방, 지갑, 플래그(밝힌 방과 연 문)는 저장하지 않고(주인이 저장합니다), 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 같은 카탈로그로 연 저택에 호출해야 합니다. 데이터가 깨졌거나 부와 가구의 수가 다르면 false 를 반환하고 상태는 그대로입니다.
         *        부의 체력(잡힌 부는 0, 나머지는 정의의 최대까지), 없는 방과 가구도 거절합니다.
         */
        SW_DECLARE_STATE_IO();

        GhostEncounter&            getEncounter() { return _encounter; }
        const GhostEncounter&      getEncounter() const { return _encounter; }
        const hashed_string&       getCurrentRoom() const { return _currentRoom; }
        bool                       isRoomLit( const hashed_string& roomID ) const;
        const HidingGhostInstance* findHidingGhost( const hashed_string& booID ) const;
        int32                      countCaughtHidingGhosts() const;
        bool                       isSearched( const hashed_string& furnitureID ) const;

    private:
        GhostMansion( GhostEncounter&& encounter, const GhostCatalog& catalog, const LootCatalog& loot, AreaGraph& areaGraph, GameFlags& flags, Inventory& inventory, Wallet& wallet, uint32 seed );
        [[nodiscard]] optional<int32> findFurnitureIndex( const hashed_string& furnitureID ) const;
        /** @brief 카탈로그나 그래프에 있는 방이면 true 입니다. 비어 있으면(아직 방에 들어가지 않았다) 맞습니다. */
        bool isKnownRoom( const hashed_string& roomID ) const;
        /** @brief 싸움의 이벤트를 꺼내 게임에 넘길 목록에 붙이고, 잡혔는데 아직 동전을 주지 않은 유령의 동전과 불 켜기를 처리합니다. */
        void collectEncounterEvents();
        void lightRoom( const hashed_string& roomID );
        /** @brief 맡아 둔 열쇠를 가방에 자리가 나는 만큼 줍니다. */
        void grantPendingKeys();
        void moveHidingGhostAway( size_t booIndex );
        void revealHidingGhost( size_t booIndex );
        void pushEvent( GhostMansionEventType type, const hashed_string& id, const hashed_string& room = hashed_string{}, int32 count = 0 );

    private:
        PROPERTY( CustomState )
        GhostEncounter _encounter; ///< 정의 포인터 ↔ id 가 든 유령 목록이 있어 자기 손 코덱으로 싣는다(반사 구조체 칸이면 그 목록이 빠진다)
        PROPERTY( RuntimeState )
        vector<hashed_string> _listPendingKeyRoom{}; ///< 가방이 차서 아직 주지 못한 열쇠의 방이다
        PROPERTY( RuntimeState )
        vector<uint32> _listRewardedGhost{}; ///< 지금 방에서 잡아 동전을 준 유령의 번호이다. 이벤트로 세면 잡은 뒤 `update` 앞의 저장이 동전과 불을 잃는다
        PROPERTY( RuntimeState )
        vector<CaughtRoomGhost> _listCaughtRoomGhost{}; ///< 아직 어두운 방에서 잡은 유령이다. 다시 들어가도 나오지 않아 동전을 두 번 주지 않는다. 방이 밝아지면 지운다
        PROPERTY( Transient )
        NotificationBuffer<GhostMansionEvent> _eventBuffer;
        PROPERTY( Transient )
        vector<GhostEvent> _listGhostEvent; ///< 게임에 넘길 싸움 이벤트이다
        PROPERTY( RuntimeState )
        hashed_string       _currentRoom{};
        const GhostCatalog* _pCatalog; ///< 빌린 카탈로그(생성 때 정해져 늘 있다 — 아래 빌림도 같다)
        const LootCatalog*  _pLoot;
        AreaGraph*          _pAreaGraph;
        GameFlags*          _pFlags;
        Inventory*          _pInventory; ///< 플레이어 가방(열쇠)
        Wallet*             _pWallet;    ///< 빌린 지갑(동전이며 카탈로그 통화를 쓴다)
        PROPERTY( RuntimeState )
        uint32 _seed{ 0 };
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random;
        PROPERTY( RuntimeState )
        vector<HidingGhostInstance> _listHidingGhost{}; ///< 카탈로그의 부 순서를 따른다
        PROPERTY( RuntimeState )
        vector<uint8> _listSearched{}; ///< 카탈로그의 가구 순서를 따른다(0 · 1)
    };
} // namespace sw

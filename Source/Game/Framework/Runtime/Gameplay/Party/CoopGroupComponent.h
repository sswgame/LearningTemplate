/**
 * @file CoopGroupComponent.h
 * @brief 협동 파티(여러 플레이어)의 자리입니다. 자리마다 편성(`PartyComponent`)과 가방 · 일지를 든 플레이어 오브젝트가 있고, 비면 AI 조종자가 폰을 맡습니다.
 * @details 누가 요청했는지는 연결에서만 정한다(메시지의 번호 · 이름을 믿지 않는다). 연결은 인증 주체(`INetPeers::getConnectionPrincipal`)로 앞 자리를 되찾는다.
 *          자리에 붙는 규칙 셋(퀘스트 진행 나눔 · 전리품 분배 · 대신 조종)이 여기 있다. 씬에 하나 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class PartyComponent;
    struct PartyCommand;

    /** @brief 전리품을 누가 받는지입니다. */
    ENUM()
    enum class CoopLootRule : uint8
    {
        Collector = 0, ///< 주운 사람(개인 전리품)
        TakeTurns,     ///< 사람이 앉은 자리를 차례로
        Roll,          ///< 사람이 앉은 자리 가운데 서버가 굴려서
        Count
    };

    /** @brief 협동 파티 자리 하나의 씬 데이터입니다. */
    REFLECT()
    struct SW_GAME_API CoopSeatDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Object holding the seat's party, bag and quest log; a controller object here hands its pawn to the AI" )
        GameObjectHandle _player{};
        PROPERTY( Tooltip = "AI controller that takes the seat's pawn while no player holds the seat" )
        GameObjectHandle _aiController{};
    };

    /**
     * @class CoopGroupComponent
     * @brief 협동 파티 자리의 정본입니다. 서버(권위)만 바꿉니다.
     */
    REFLECT( Category = "Framework", DisplayName = "Co-op Group", Tooltip = "Seats of the co-op party: join, leave, AI takeover, shared quest credit and loot rule" )
    class SW_GAME_API CoopGroupComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CoopGroupComponent );

        static constexpr int32  kNoConnection = -1;
        static constexpr uint32 kMaxSeat      = 8;

        explicit CoopGroupComponent( GameObject& owner );
        ~CoopGroupComponent() override = default;

        /** @brief 씬의 협동 파티입니다. 없으면 nullptr 이고, 여럿이면 먼저 등록한 것입니다. */
        [[nodiscard]] static CoopGroupComponent* find( const GameObjectManager& manager );

        /** @brief 난수 씨앗을 두고, 자리 수가 상한을 넘으면 오류를 남깁니다. */
        void onBeginPlay() override;

        /**
         * @brief 연결 @p connectionID 를 자리에 앉힙니다. 이미 앉았으면 그 자리입니다.
         * @details 같은 주체(0 이 아닌 @p principal)가 앉았던 빈 자리를 먼저 되찾고, 없으면 아무도 앉은 적 없는 자리, 그것도 없으면 빈 자리입니다. AI 가 맡던 폰은 돌려받는다.
         * @return 자리 번호입니다. 빈 자리가 없거나 연결 번호가 음수면 비어 있습니다.
         */
        [[nodiscard]] optional<uint32> join( int32 connectionID, uint64 principal );
        /** @brief 연결이 떠났습니다. 자리는 주체를 기억한 채 비고, 폰은 AI 조종자가 맡습니다. */
        void leave( int32 connectionID );

        [[nodiscard]] optional<uint32> findSeatOf( int32 connectionID ) const;
        /** @brief 자리 @p seat 의 편성입니다. 자리 · 오브젝트 · 컴포넌트가 없으면 nullptr 입니다. */
        [[nodiscard]] PartyComponent* findParty( uint32 seat ) const;
        /** @brief 연결 @p connectionID 가 자기 자리의 편성에 낸 요청입니다. 자리가 없으면 거절합니다. */
        [[nodiscard]] bool executeFrom( int32 connectionID, const PartyCommand& command );

        /**
         * @brief @p pawnObject 가 한 일을 @p logOwner(자리의 플레이어 오브젝트)의 일지도 세면 true 입니다.
         * @details 쥔 조종자가 다른 자리의 것이고, `_questShareRange` 가 0 이거나 그 거리 안이어야 한다. 일지마다 따로 세므로 다시 나누는 일은 없다.
         */
        [[nodiscard]] bool isSharedCredit( const GameObject& logOwner, const GameObject& pawnObject ) const;
        /** @brief @p collector 가 주운 전리품을 받을 오브젝트입니다. 자리가 아니거나 사람이 둘보다 적으면 @p collector 입니다(게임 스레드). */
        [[nodiscard]] const GameObject& chooseLootRecipient( const GameObject& collector );

        uint32 getSeatCount() const { return static_cast<uint32>( _listSeatDef.size() < kMaxSeat ? _listSeatDef.size() : kMaxSeat ); }

        FUNCTION( Watch = "Coop.HumanCount", Tooltip = "Seats held by a connected player" )
        int32 getHumanCount() const;
        /** @brief 개발 명령 `coop.join <object> <connection>` — 연결 번호로 자리에 앉힙니다. */
        FUNCTION( DevCommand = "coop.join", Tooltip = "Seat a connection in the co-op group" )
        bool joinByNumber( int32 connectionID ) { return join( connectionID, 0 ).has_value(); }
        FUNCTION( DevCommand = "coop.leave", Tooltip = "Free the seat of a connection" )
        void leaveByNumber( int32 connectionID ) { leave( connectionID ); }

    private:
        struct Seat
        {
            uint64 _principal{ 0 };
            int32  _connectionID{ kNoConnection };
            bool   _bClaimed{ false }; ///< 누가 앉은 적이 있다
        };

        void ensureSeats();
        /** @brief 첫 굴림 앞에 씨앗을 한 번 넣습니다. 플레이 시작에 넣으면 되살린 난수 상태를 덮는다. */
        void ensureSeeded();
        /** @brief 자리 @p seat 를 지금 쥔 조종자(사람이면 플레이어, 아니면 AI)의 오브젝트입니다. */
        const GameObjectHandle& findControllerOf( uint32 seat ) const;
        void                    handOver( uint32 seat, bool bToPlayer );
        optional<uint32>        findSeatOfController( const GameObject& object ) const;

    private:
        PROPERTY( Category = "Co-op", DisplayName = "Seats" )
        vector<CoopSeatDef> _listSeatDef{};
        PROPERTY( Category = "Co-op", DisplayName = "Quest Share Range", Tooltip = "A seat shares the progress of another seat's pawn within this distance; 0 is any distance", Min = 0.0, Units = m )
        float32 _questShareRange{ 0.0f };
        PROPERTY( Category = "Co-op", DisplayName = "Loot Rule" )
        CoopLootRule _lootRule{ CoopLootRule::Collector };
        PROPERTY( Category = "Co-op", DisplayName = "Loot Seed", Tooltip = "Seed of the server's loot rolls", Min = 1 )
        uint32 _lootSeed{ 1 };
        // 자리는 지금 붙어 있는 접속이다. 상태를 되살려도 접속은 되돌아오지 않아 싣지 않는다.
        PROPERTY( Transient )
        vector<Seat> _listSeat{}; ///< `_listSeatDef` 와 같은 차례, 실행 중에만 있다
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        uint32 _lootCursor{ 0 };
        PROPERTY( RuntimeState )
        uint8 _bSeeded : 1; ///< 난수에 씨앗을 넣었다
    };
} // namespace sw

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
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Runtime/Gameplay/Mark/PingBoard.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class PartyComponent;
    class PawnComponent;
    class RaisingComponent;
    class RemoteControllerComponent;
    struct PartyCommand;

    /** @brief 전리품을 누가 받는지입니다. */
    ENUM()
    enum class CoopLootRule : uint8
    {
        Collector = 0, ///< 주운 사람(개인 전리품)
        TakeTurns,     ///< 사람이 앉은 자리를 차례로
        Roll,          ///< 사람이 앉은 자리 가운데 서버가 굴려서
        Count,
    };

    /** @brief 팀이 함께 보는 표식 하나입니다. 대상 핸들은 이 월드의 것이고, 넷 메시지에는 네트 번호(`NetObjectTableSubsystem`)로 싣습니다. */
    struct CoopPing
    {
        float3           _position{};
        PingType         _type{ PingType::Move };
        GameObjectHandle _target{}; ///< 따라가는 대상(적 태그). 비면 자리에 선다

        bool operator==( const CoopPing& other ) const
        {
            // 대상이 있으면 자리는 견주지 않는다: 움직이는 대상마다 다시 보내지 않는다(받는 쪽이 대상을 따라간다)
            const bool bSamePlace = _position._x == other._position._x && _position._y == other._position._y && _position._z == other._position._z;
            return _type == other._type && _target == other._target && ( _target.isValid() || bSamePlace );
        }
    };

    /** @brief 협동 파티 자리 하나의 씬 데이터입니다. */
    REFLECT()
    struct SW_GAME_API CoopSeatDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Object holding the seat's party, bag and quest log (empty: spawned from the group's Player Prefab when a connection joins); a controller object here hands its pawn to the AI" )
        GameObjectHandle _player{};
        PROPERTY( Tooltip = "AI controller that takes the seat's pawn while no player holds the seat" )
        GameObjectHandle _aiController{};
    };

    /** @brief 세이브에 남는 자리 하나의 기록입니다. 접속은 되살리지 않으므로 사람 쪽 사실만 든다. */
    REFLECT()
    struct SW_GAME_API CoopSeatSave
    {
        REFLECT_BODY();

        PROPERTY()
        GameObjectHandle _spawnedPlayer{}; ///< 씬에 플레이어 오브젝트가 없는 자리에 접속이 세운 것
        PROPERTY()
        uint64 _principal{ 0 }; ///< 마지막에 앉은 주체(0 은 이름 없는 접속)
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

        static constexpr int32  kNoConnection   = -1;
        static constexpr int32  kHostConnection = -2; ///< 이 기계의 플레이어(리슨 호스트)가 앉은 자리 — 연결이 없다
        static constexpr uint32 kMaxSeat        = 8;

        explicit CoopGroupComponent( GameObject& owner );
        ~CoopGroupComponent() override = default;

        /** @brief 씬의 협동 파티입니다. 없으면 nullptr 이고, 여럿이면 먼저 등록한 것입니다. */
        [[nodiscard]] static CoopGroupComponent* find( const GameObjectManager& manager );
        /** @brief 협동 자리 @p seat 의 폰 오브젝트 이름(`CoopPawn<자리>`)입니다. 서버의 폰과 클라이언트의 몸이 같은 이름을 씁니다. */
        [[nodiscard]] static hashed_string makePawnName( uint32 seat );

        /** @brief 난수 씨앗을 두고, 자리 수가 상한을 넘으면 오류를 남깁니다. */
        void onBeginPlay() override;
        /** @brief 자리마다의 표식 수명 · 도배 제한을 흘립니다. */
        void onTick( TickContext& context ) override;

        /** @brief 표식을 달고 따라갈 수 있는 대상(전투원 · 맞을 수 있는 것)이면 true 입니다. */
        [[nodiscard]] static bool canTag( const GameObject& object );
        /** @brief 두 오브젝트의 자극 원천(`AIStimulusSourceComponent`) 팀이 같으면 true 입니다. 원천이 없으면 편을 몰라 false 입니다. */
        [[nodiscard]] static bool isAlly( const GameObject& self, const GameObject& other );

        /**
         * @brief 연결 @p connectionID 의 표식을 서버가 판정해 자기 자리에 세웁니다(같은 자리 · 대상이면 거둔다). 새로 세웠으면 그 자리의 동료에게 명령합니다
         *        (`Move` · `Item` 은 그곳으로, 대상이 있는 `Enemy` 는 공격, `Help` 는 따라와).
         * @details 권위 월드만, 자리가 있고 폰이 있고 자리가 `MarkRules::_aimDistance` 안이고 좌표가 유한해야 한다. 도배 제한 · 개수 상한은 `PingBoard` 가 건다.
         *          @p target 이 있으면 `canTag` 여야 하고, 자리와 거리는 이 월드의 대상 자리로 잽니다(보낸 자리를 믿지 않는다).
         */
        [[nodiscard]] bool placePing( int32 connectionID, PingType type, const float3& position, const GameObjectHandle& target = GameObjectHandle{} );
        /** @brief 클라이언트 월드의 표식 요청입니다. `PartyReplicationClient` 가 서버에 보냅니다. */
        void submitMark( PingType type, const float3& position, const GameObjectHandle& target = GameObjectHandle{} ) { _listOutgoingMark.push_back( CoopPing{ position, type, target } ); }
        /** @brief 권위 월드의 이 기계 플레이어(리슨 서버 호스트 — 연결이 없어 자리의 보드를 쓰지 않는다)의 표식입니다. `MarkComponent` 가 자기 보드를 그대로 싣고, 앉은 연결에 팀 표식으로 갑니다. */
        void setHostMarks( vector<CoopPing> listMark ) { _listHostMark = std::move( listMark ); }
        /** @brief 호스트가 새로 세운 표식으로 자리 0 의 동료에게 명령합니다. 원격 연결이 자리 0 에 앉아 있으면 그 편성은 그 연결의 것이라 아무것도 하지 않습니다. */
        void commandHostParty( PingType type, const float3& position, const GameObjectHandle& target );
        void takeOutgoingMarks( vector<CoopPing>& outListMark );
        /** @brief 팀 표식 규칙입니다. 클라이언트가 서버의 거절을 미리 가릴 때 읽습니다. */
        const MarkRules& getMarkRules() const { return _markRules; }
        /** @brief 권위 월드에서 팀의 모든 표식입니다(자리 · 세운 차례, 끝에 호스트의 것). 대상이 사라진 표식은 뺍니다. */
        [[nodiscard]] vector<CoopPing> collectMarks() const;
        /** @brief 이 월드의 `MarkComponent` 가 자기 보드 밖에서 그릴 팀 표식입니다(권위면 자리의 것 — 호스트 것은 자기 보드에 있다, 클라이언트면 받은 것). */
        [[nodiscard]] vector<CoopPing> collectVisibleMarks() const;
        /** @brief 서버가 보낸 팀의 표식입니다(클라이언트 월드). */
        const vector<CoopPing>& getReplicatedMarks() const { return _listReplicatedMark; }
        void                    setReplicatedMarks( const vector<CoopPing>& listMark ) { _listReplicatedMark = listMark; }
        /** @brief 이 월드의 표식 수입니다(권위면 자리의 것, 클라이언트면 받은 것). */
        FUNCTION( Watch = "Coop.MarkCount", Tooltip = "Team marks known in this world" )
        int32 countMarks() const;
        /** @brief 개발 명령 `coop.mark <object> <connection> <type> <target>` — 그 연결이 @p targetName 의 자리에 @p typeName(`PingType`) 표식을 세웁니다. */
        FUNCTION( DevCommand = "coop.mark", Tooltip = "Place a team mark for a connection at the named object" )
        bool markByName( int32 connectionID, const hashed_string& typeName, const hashed_string& targetName );

        /**
         * @brief 연결 @p connectionID 를 자리에 앉힙니다. 이미 앉았으면 그 자리입니다.
         * @details 같은 주체(0 이 아닌 @p principal)가 앉았던 빈 자리를 먼저 되찾고, 없으면 아무도 앉은 적 없는 자리(세이브에 주체가 남은 자리는 뺀다), 그것도 없으면 빈 자리입니다.
         *          빈 자리의 플레이어 오브젝트(가방 · 일지 · 편성)는 다음에 앉는 사람이 이어받는다 — 호스트 세이브의 협동처럼 자리에 속한다. AI 가 맡던 폰은 돌려받는다.
         * @return 자리 번호입니다. 빈 자리가 없거나 연결 번호가 음수면 비어 있습니다.
         */
        [[nodiscard]] optional<uint32> join( int32 connectionID, uint64 principal );
        /**
         * @brief 이 기계의 플레이어(리슨 호스트)를 자리 0 에 앉힙니다. 연결보다 먼저 불러 첫 원격 연결이 씬의 플레이어 오브젝트를 함께 쓰지 않게 합니다. 이미 앉았으면 그대로입니다.
         * @details 자리 0 의 플레이어는 이 기계의 플레이어 조종자가 든 씬 오브젝트다(언리얼 리슨 서버가 접속 앞에 제 `PlayerController` 를 로그인시키는 것과 같다).
         * @return 자리 0 이 호스트의 것이면 true 입니다. 씬에 자리 0 의 플레이어 오브젝트가 없거나 연결이 먼저 앉았으면 false 입니다.
         */
        bool joinHost();
        /** @brief 연결이 떠났습니다. 자리는 주체를 기억한 채 비고, 폰은 AI 조종자가 맡습니다. */
        void leave( int32 connectionID );

        [[nodiscard]] optional<uint32> findSeatOf( int32 connectionID ) const;
        /** @brief 자리 @p seat 의 폰입니다(사람이면 플레이어, 아니면 AI, 대신 조종할 것이 없는 빈 자리면 원격 조종자가 남긴 것). 없으면 nullptr 입니다. */
        [[nodiscard]] PawnComponent* findPawn( uint32 seat ) const;
        /** @brief 자리 @p seat 의 플레이어 오브젝트의 원격 조종자입니다. 연결이 앉은 적이 없으면 nullptr 입니다. */
        [[nodiscard]] RemoteControllerComponent* findRemoteController( uint32 seat ) const;
        /** @brief 자리의 폰을 세우는 프리팹입니다. 클라이언트가 같은 몸을 세운다. */
        const AssetRef<PrefabAsset>& getPawnPrefab() const { return _pawnPrefab; }
        /** @brief 자리 @p seat 의 편성입니다. 자리 · 오브젝트 · 컴포넌트가 없으면 nullptr 입니다. */
        [[nodiscard]] PartyComponent* findParty( uint32 seat ) const;
        /** @brief 자리 @p seat 의 플레이어가 키우는 대상입니다. 자리 · 오브젝트 · 컴포넌트가 없으면 nullptr 입니다. */
        [[nodiscard]] RaisingComponent* findRaising( uint32 seat ) const;
        /** @brief 연결 @p connectionID 가 자기 자리의 편성에 낸 요청입니다. 자리가 없으면 거절합니다. */
        [[nodiscard]] bool executeFrom( int32 connectionID, const PartyCommand& command ) const;

        /**
         * @brief @p pawnObject 가 한 일을 @p logOwner(자리의 플레이어 오브젝트)의 일지도 세면 true 입니다.
         * @details 쥔 조종자가 다른 자리의 것이고, `_questShareRange` 가 0 이거나 그 거리 안이어야 한다. 일지마다 따로 세므로 다시 나누는 일은 없다.
         */
        [[nodiscard]] bool isSharedCredit( const GameObject& logOwner, const GameObject& pawnObject ) const;
        /**
         * @brief 전리품 규칙(차례 · 굴림)이 고른 받을 사람입니다. 규칙이 고르지 않으면 nullptr 이고 주운 쪽이 받습니다(게임 스레드).
         * @details 고르지 않는 때는 주운 사람이 갖는 규칙, 파티 밖의 @p collector, 가방(`IItemCollector`)을 가진 사람 자리가 둘보다 적을 때다. 차례는 고른 사람에게 준 뒤에만 `commitLootTurn` 이 넘긴다.
         */
        [[nodiscard]] const GameObject* chooseLootRecipient( const GameObject& collector );
        /** @brief 지급에 성공했을 때 차례를 넘깁니다(`TakeTurns`). 가방이 차서 못 받으면 차례가 그대로다. */
        void commitLootTurn() { ++_lootCursor; }
        /** @brief 넘긴 차례 하나를 되돌립니다(주운 것의 파괴를 되감았다 — `PickupComponent::undoPickUp`). 마지막 차례 하나만 물리므로 그 사이 다른 줍기가 차례를 넘겼으면 순서가 어림이고, 굴림 규칙의 난수는 되돌리지 않습니다. */
        void revertLootTurn() { _lootCursor = _lootCursor > 0 ? _lootCursor - 1 : 0; }
        /** @brief 이 월드가 전리품을 지급해도 되는지입니다. 협동 파티의 넷 월드는 규칙과 무관하게 권위만 지급합니다(클라이언트가 자기에게 주면 서버의 것이 남아 두 번 줍는다). */
        [[nodiscard]] bool canGrantLoot() const;

        uint32 getSeatCount() const { return static_cast<uint32>( _listSeatDef.size() < kMaxSeat ? _listSeatDef.size() : kMaxSeat ); }

        FUNCTION( Watch = "Coop.HumanCount", Tooltip = "Seats held by a person: connected players and the listen host" )
        int32 getHumanCount() const;
        /** @brief 개발 명령 `coop.join <object> <connection>` — 연결 번호로 자리에 앉힙니다. */
        FUNCTION( DevCommand = "coop.join", Tooltip = "Seat a connection in the co-op group" )
        bool joinByConnectionID( int32 connectionID ) { return join( connectionID, 0 ).has_value(); }
        FUNCTION( DevCommand = "coop.leave", Tooltip = "Free the seat of a connection" )
        void leaveByConnectionID( int32 connectionID ) { leave( connectionID ); }
        /** @brief 개발 명령 `coop.use <object> <connection> <target>` — 그 연결의 폰이 @p targetName 의 상호작용을 끝냅니다. 한 프로세스 시나리오가 클라이언트 입력 없이 둘째 사람의 행동을 만든다. */
        FUNCTION( DevCommand = "coop.use", Tooltip = "Make the pawn of a connection finish the interaction of the named object" )
        bool useByConnection( int32 connectionID, const hashed_string& targetName );

    private:
        friend struct CoopGroupComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        struct Seat
        {
            PingBoard _marks{};
            int32     _connectionID{ kNoConnection };
            bool      _bClaimed{ false }; ///< 이 실행에서 누가 앉은 적이 있다
        };

        /** @brief 자리마다의 표식 가운데 대상이 살아 있는 것을 @p outListMark 뒤에 더합니다. */
        void appendSeatMarks( vector<CoopPing>& outListMark ) const;
        void ensureSeats();
        /** @brief 빈 자리 @p seat 를 @p connectionID 의 것으로 적고, 권위 월드면 플레이어 · 폰 · 함께 하는 퀘스트를 갖춥니다. */
        void occupySeat( uint32 seat, int32 connectionID, uint64 principal );
        /** @brief 첫 굴림 앞에 씨앗을 한 번 넣습니다. 플레이 시작에 넣으면 되살린 난수 상태를 덮는다. */
        void ensureSeeded();
        /** @brief 자리 @p seat 를 지금 쥔 조종자(사람이면 플레이어, 아니면 AI)의 오브젝트입니다. */
        GameObjectHandle findControllerOf( uint32 seat ) const;
        void             handOver( uint32 seat, bool bToPlayer );
        optional<uint32> findSeatOfController( const GameObject& object ) const;
        /** @brief 권위 월드에서 자리의 플레이어 오브젝트(상태)와 원격 조종자를 세웁니다. */
        void preparePlayer( GameObjectManager& manager, uint32 seat, int32 connectionID );
        /** @brief 사람이 둘 이상이면 `_listSharedQuest` 를 앉은 자리의 일지마다 받게 합니다. 한 자리에 진행이 있으면 그 퀘스트의 진행만 가져옵니다. */
        void shareQuests( const GameObjectManager& manager ) const;
        /** @brief 접속이 세운 플레이어 오브젝트의 일지 · 가방 · 평판 · 육성을 먼저 열린 자리의 것과 같은 정의로 엽니다. 새것은 비어 있고, 세이브에서 되살린 것은 보관하던 진행 · 내용이 적용된다. */
        void openPlayerState( const GameObjectManager& manager, const GameObject& player ) const;
        /** @brief 자리의 조종자가 폰이 없고 AI 도 쥔 폰이 없으면 `_pawnPrefab` 을 세워 쥐게 합니다. */
        void ensurePawn( GameObjectManager& manager, uint32 seat );
        /** @brief 자리 @p seat 의 플레이어 오브젝트입니다. 씬에 적은 것, 없으면 접속이 세운 것입니다(둘 다 없으면 무효 핸들). */
        [[nodiscard]] GameObjectHandle findPlayerHandle( uint32 seat ) const;

    private:
        PROPERTY( Category = "Co-op", DisplayName = "Seats" )
        vector<CoopSeatDef> _listSeatDef{};
        PROPERTY( Category = "Co-op", DisplayName = "Player Prefab", Tooltip = "Player state object (bag, quest log, party) spawned for a seat that has no player object in the scene" )
        AssetRef<PrefabAsset> _playerPrefab{};
        PROPERTY( Category = "Co-op", DisplayName = "Pawn Prefab", Tooltip = "Body spawned for a joined seat whose controller and AI stand-in hold no pawn (empty: none)" )
        AssetRef<PrefabAsset> _pawnPrefab{};
        PROPERTY( Category = "Co-op", DisplayName = "Pawn Start", Tooltip = "Where Pawn Prefab bodies are placed (empty: this object)" )
        GameObjectHandle _pawnStart{};
        PROPERTY( Category = "Co-op", DisplayName = "Shared Quests", Tooltip = "Quests every seated player receives once two or more players are seated" )
        vector<hashed_string> _listSharedQuest{};
        PROPERTY( Category = "Co-op", DisplayName = "Quest Share Range", Tooltip = "A seat shares the progress of another seat's pawn within this distance; 0 is any distance", Min = 0.0, Units = m )
        float32 _questShareRange{ 0.0f };
        PROPERTY( Category = "Co-op", DisplayName = "Mark Rules", Tooltip = "Rules of the team marks (lifetime, spam limit, marks per seat, reach)" )
        MarkRules _markRules{};
        PROPERTY( Category = "Co-op", DisplayName = "Loot Rule" )
        CoopLootRule _lootRule{ CoopLootRule::Collector };
        PROPERTY( Category = "Co-op", DisplayName = "Loot Seed", Tooltip = "Seed of the server's loot rolls", Min = 1 )
        uint32 _lootSeed{ 1 };
        // 접속에 딸린 것이라 싣지 않는다. 상태를 되살려도 접속은 되돌아오지 않는다.
        PROPERTY( NoSave )
        vector<Seat> _listSeat{}; ///< `_listSeatDef` 와 같은 차례, 접속마다 다시 채운다
        PROPERTY( RuntimeState )
        vector<CoopSeatSave> _listSeatSave{}; ///< `_listSeatDef` 와 같은 차례
        // 보낼 요청과 서버에서 받은 표식은 연결에 딸려 있어 싣지 않는다.
        PROPERTY( NoSave )
        vector<CoopPing> _listOutgoingMark{};
        PROPERTY( NoSave )
        vector<CoopPing> _listHostMark{};
        PROPERTY( NoSave )
        vector<CoopPing> _listReplicatedMark{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        uint32 _lootCursor{ 0 };
        PROPERTY( RuntimeState )
        uint8 _bSeeded : 1; ///< 난수에 씨앗을 넣었다
    };
} // namespace sw

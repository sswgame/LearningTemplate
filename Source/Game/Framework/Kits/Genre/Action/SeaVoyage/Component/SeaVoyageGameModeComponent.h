/**
 * @file SeaVoyageGameModeComponent.h
 * @brief 항해 키트(`Game_SeaVoyage`)의 디렉터 — 씬의 물리 배 두 척과 규칙(`SeaVoyageSimulation`)을 잇고 판을 돌립니다.
 * @details 배의 움직임은 `BoatComponent` · `BuoyancyComponent` 가 내고, 디렉터는 자세를 읽어 규칙에 넣은 뒤 조타 · 돛 · 닻 · 칸 침수를 돌려줍니다.
 *          적선을 가라앉히거나 빼앗으면 이기고, 내 배가 가라앉거나 플레이어가 쓰러지면 집니다. 시나리오: `dev/game/automation/sea_voyage/voyage.scenario.xml`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSimulation.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Network/NetPoseTrack.h"
#include "Game/Framework/Runtime/Base/Network/NetSelfPose.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Duration;
    class GameObjectManager;
    struct SeaCrewInput;
    struct SeaVoyageSnapshot;

    /** @brief 배의 월드 기준 틀입니다(갑판 위의 것을 흔들리는 배에 얹는다). */
    struct SeaShipFrame
    {
        float3 _origin{};
        float3 _right{ 1.0f, 0.0f, 0.0f };
        float3 _up{ 0.0f, 1.0f, 0.0f };
        float3 _forward{ 0.0f, 0.0f, 1.0f };

        /** @brief 갑판 로컬 (@p deck.x 우현, @p height 위, @p deck.y 선수)의 월드 자리입니다. */
        float3 toWorld( const float2& deck, float32 height ) const { return _origin + _right * deck._x + _up * height + _forward * deck._y; }
    };

    /** @brief 호스트가 보는 원격 선원 하나입니다. 갑판의 사람과 키는 하나라, 축을 잡은 선원 가운데 먼저 온 사람의 것을 쓴다. */
    struct SeaCrewSeat
    {
        int32       _crewID{ 0 }; ///< 부른 쪽이 정한 번호(허브는 연결 번호)
        float2      _walk{};      ///< 다음 조작까지 유지. 아래 조타도 같다
        float2      _helm{};
        NetInputAck _ack{};
    };

    /**
     * @class SeaVoyageGameModeComponent
     * @brief 파일 머리말 참고.
     */
    REFLECT( Category = "SeaVoyage", DisplayName = "Sea Voyage Game Mode", Tooltip = "Runs a naval match on two physics boats: hull damage and flooding, broadsides, boarding, sea chart, docking and diving" )
    class SW_KIT_API SeaVoyageGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit SeaVoyageGameModeComponent( GameObject& owner );
        ~SeaVoyageGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 걷기 · 조타 입력(길이 1 이하)입니다. 다음 갱신까지 유지합니다. @p helm 은 x 키, y 추력입니다. */
        void setMoveInput( const float2& walk, const float2& helm )
        {
            _walk = walk;
            _helm = helm;
        }
        /** @brief 이번 걸음에 할 일을 겁니다. 다음 갱신이 쓰고 지웁니다. */
        void requestAttack() { _orders._bAttack = SW_TRUE; }
        void requestFire() { _orders._bFire = SW_TRUE; }
        void requestDock() { _orders._bDock = SW_TRUE; }
        void requestDive() { _orders._bDive = SW_TRUE; }
        void requestFish() { _orders._bFish = SW_TRUE; }
        void requestUpgrade() { _orders._bUpgrade = SW_TRUE; }
        void toggleAnchor() { _bAnchorToggled = SW_TRUE; }
        /** @brief 돛 활대를 @p delta 만큼 더 풉니다(0..1 안). */
        void adjustSailTrim( float32 delta );
        /** @brief 원격 선원 @p crewID 의 조작을 얹습니다(호스트). 축은 그 선원의 다음 입력까지 유지하고, 깃발 · 돛은 한 번 겁니다. 값은 다시 잘라 받습니다. */
        void applyCrewInput( int32 crewID, const SeaCrewInput& input );
        /** @brief 떠난 원격 선원의 축을 놓습니다(호스트). */
        void releaseCrew( int32 crewID );
        /** @brief 선원 @p crewID 에게 보낼 상태에 그 선원의 조작을 어디까지 치렀는지와 남이 걷는 중인지를 적습니다(호스트). */
        void writeCrewReply( int32 crewID, SeaVoyageSnapshot& inoutSnapshot ) const;
        /** @brief 지금까지 모인 이쪽 조작입니다(클라이언트가 호스트에 올릴 때). 한 번짜리 요청은 남아 있으므로 보낸 뒤 `clearCrewRequests` 로 비웁니다. */
        SeaCrewInput makeCrewInput() const;
        /** @brief 한 번짜리 요청(깃발 · 닻 · 돌린 돛)을 비웁니다. 축은 다음 입력까지 남습니다. */
        void clearCrewRequests();

        // ---- 읽기 ----
        bool                       isAcceptingInput() const override { return isStarted() && isMatchEnded() == false && isAutoPlayOn() == false; }
        bool                       hasVoyage() const { return _bReady == SW_TRUE; }
        const SeaVoyageSimulation& getSimulation() const { return _sim; }
        /** @brief 배 @p ship 의 지금 기준 틀입니다. 배 오브젝트가 없으면 비어 있습니다. */
        optional<SeaShipFrame> findShipFrame( const GameObjectManager& manager, int32 ship ) const;

        // ---- 그릴 자세(호스트를 따르는 판은 받은 표본 사이를 이은 값이고 플레이어는 내 걷기를 예측한 값, 스스로 돌리는 판은 규칙의 값 그대로) ----
        SeaFighter makeShownPlayer() const;
        SeaFighter makeShownCrew( int32 ship, size_t index ) const;
        SeaFighter makeShownBoarder( size_t index ) const;
        float32    computeShownDiveDepth() const;
        /** @brief 포탄 @p ball 이 난 시간(초)입니다. 궤적이 정해져 있어 받은 시각에서 서버 시계만큼 이어 갑니다. 나는 시간을 넘을 수 있습니다. */
        float32 computeShownBallTime( const SeaBall& ball ) const { return ball._time + _hostTrack.getSecondsSinceSample(); }

        FUNCTION( Watch = "SeaVoyage.Hits", Tooltip = "Cannon balls that hit the enemy ship" )
        optional<int32> findHitCount() const;
        FUNCTION( Watch = "SeaVoyage.EnemyHull", Tooltip = "Remaining hull of the enemy ship (1 = intact)" )
        optional<float32> findEnemyHull() const;
        FUNCTION( Watch = "SeaVoyage.PlayerFlood", Tooltip = "Average water in the player ship (0..1)" )
        optional<float32> findPlayerFlood() const;
        FUNCTION( Watch = "SeaVoyage.Charted", Tooltip = "Sites already on the sea chart" )
        optional<int32> findChartedCount() const;
        FUNCTION( Watch = "SeaVoyage.Boarding", Tooltip = "1 while crews fight on one deck" )
        optional<int32> findBoarding() const;
        FUNCTION( Watch = "SeaVoyage.Gold", Tooltip = "Gold salvaged from wrecks" )
        optional<int32> findGold() const;
        FUNCTION( Watch = "SeaVoyage.InPort", Tooltip = "1 while the player ship is inside a harbour" )
        optional<int32> findInPort() const;
        FUNCTION( Watch = "SeaVoyage.Docks", Tooltip = "Times the ship was repaired in a harbour" )
        optional<int32> findDockCount() const;
        FUNCTION( Watch = "SeaVoyage.Upgrades", Tooltip = "Ship upgrades bought in harbours" )
        optional<int32> findUpgradeCount() const;
        FUNCTION( Watch = "SeaVoyage.Fish", Tooltip = "Fish caught from the deck" )
        optional<int32> findFishCount() const;
        FUNCTION( Watch = "SeaVoyage.Biting", Tooltip = "1 while a fish is on the hook and can be pulled" )
        optional<int32> findBiting() const;
        FUNCTION( Watch = "SeaVoyage.DeckForward", Tooltip = "Player position along the deck toward the bow, in metres" )
        optional<float32> findDeckForward() const;
        FUNCTION( Watch = "SeaVoyage.Depth", Tooltip = "Sea depth under the player ship, in metres" )
        optional<float32> findDepth() const;
        FUNCTION( Watch = "SeaVoyage.SailTrim", Tooltip = "How far the sail boom is let out (0 hauled in, 1 let out)" )
        float32 getSailTrim() const { return _sailTrim; }
        FUNCTION( Watch = "SeaVoyage.Grounded", Tooltip = "1 while the player ship sits on a shoal" )
        optional<int32> findGrounded() const;
        FUNCTION( Watch = "SeaVoyage.PlayerHealth", Tooltip = "Health of the player on deck" )
        optional<float32> findPlayerHealth() const;
        FUNCTION( Watch = "SeaVoyage.PlayerDeck", Tooltip = "Ship whose deck the player stands on (0 own, 1 enemy after boarding it)" )
        optional<int32> findPlayerDeck() const;
        FUNCTION( Watch = "SeaVoyage.Diving", Tooltip = "1 while the player dives" )
        optional<int32> findDiving() const;

        [[nodiscard]] FUNCTION( DevCommand = "seavoyage.flood", Tooltip = "Fill every section of the player ship with water (0..1)" ) bool devFlood( float32 water );

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;
        /**
         * @brief 규칙을 돌리는 대신 호스트가 보낸 상태를 덮습니다(클라이언트). 침수를 폰툰에 싣고, 판이 끝났으면 결과를 냅니다. 프레임마다 부릅니다.
         * @details 규칙은 받은 상태 그대로이고, 배 두 척과 갑판 위의 사람은 월드 서버 시계를 따라 표본 사이를 이은 자세로 보인다(`NetPoseTrack`). @p sendInterval 은 호스트가 보내는 간격이다.
         * @return 칸 수가 이 판과 맞지 않으면 false 입니다.
         */
        [[nodiscard]] bool applyHostSnapshot( const SeaVoyageSnapshot& snapshot, Duration sendInterval );
        /** @brief 클라이언트: 호스트에 마지막으로 보낸 조작 @p sent 의 걷기를 플레이어의 그리는 자리에 바로 적용합니다. 보낸 뒤 프레임마다 부릅니다. 규칙 상태는 받은 그대로입니다. */
        void predictPlayer( GameSeconds frameTime, const SeaCrewInput& sent );

    private:
        /** @brief 걷기를 잡은 첫 원격 선원입니다. 없으면 nullptr 입니다. */
        const SeaCrewSeat* findWalkingCrew() const;
        /** @brief 조타를 잡은 첫 원격 선원의 조타입니다. 없으면 0 입니다. */
        float2 computeCrewHelm() const;
        /** @brief 받은 표본 사이를 이은 플레이어입니다(예측 앞). */
        SeaFighter makeTrackedPlayer() const;
        /** @brief 두 배의 자세를 규칙에 넣습니다. 배가 없으면 false 입니다. */
        [[nodiscard]] bool readShips( const GameObjectManager& manager );
        /** @brief 규칙의 조타 · 침수를 물리 배에 돌려줍니다. */
        void writeShips( GameObjectManager& manager );
        /** @brief 선체 칸의 물을 폰툰에 싣습니다. */
        void writeFlood( GameObjectManager& manager ) const;
        /** @brief 승패가 났으면 판을 끝냅니다. */
        void finishIfDecided();
        /** @brief 받은 상태(`_sim`)의 배 · 사람 자세를 표본으로 넣습니다. */
        void observeHostPoses();
        /** @brief 칸 @p slot 의 이은 갑판 자리 · 방향을 @p fighter 에 얹습니다. 표본이 없으면 그대로입니다. */
        SeaFighter makeShownFighter( size_t slot, const SeaFighter& fighter ) const;
        /** @brief 배 번호 @p ship 의 씬 오브젝트 핸들입니다. */
        const GameObjectHandle& getShipHandle( int32 ship ) const { return ship == SeaVoyageSimulation::kPlayerShip ? _playerShip : _enemyShip; }

    private:
        PROPERTY( Required, Category = "Ships", DisplayName = "Player Ship", Tooltip = "Object with BoatComponent and BuoyancyComponent the player sails" )
        GameObjectHandle _playerShip{};
        PROPERTY( Required, Category = "Ships", DisplayName = "Enemy Ship" )
        GameObjectHandle _enemyShip{};
        PROPERTY( Required, Category = "Ships", DisplayName = "Player Ship Kind", Tooltip = "Ship entry of the sea voyage catalog" )
        hashed_string _playerShipKind{};
        PROPERTY( Required, Category = "Ships", DisplayName = "Enemy Ship Kind" )
        hashed_string _enemyShipKind{};

        BoundAssetRef<SeaVoyageCatalog> _pCatalog;
        PROPERTY( RuntimeState )
        SeaVoyageSimulation _sim{}; ///< 판 상태. 카탈로그에서 묶은 것은 싣지 않아 읽은 뒤 `acceptReadState` 로 맞춘다(`serializeGameState`)
        PROPERTY( Transient )
        NetPoseTrack _hostTrack{}; ///< 클라이언트: 호스트가 보낸 배 · 사람 자세
        PROPERTY( Transient )
        float2 _walk{};
        PROPERTY( Transient )
        float2 _helm{};
        PROPERTY( Transient )
        SeaVoyageCommand _orders{}; ///< 입력이 건 요청. 다음 갱신이 쓰고 비운다
        PROPERTY( Transient )
        vector<SeaCrewSeat> _listCrewSeat{}; ///< 호스트: 조작을 보낸 원격 선원(온 차례)
        PROPERTY( Transient )
        NetSelfPose _selfPose{}; ///< 클라이언트: 내가 걷는 플레이어의 예측 자리(갑판 로컬)
        PROPERTY( Transient )
        SeaFighter _predictedPlayer{}; ///< 클라이언트: 예측하는 동안의 속도 · 방향. 자리는 `_selfPose` 가 든다
        PROPERTY( Transient )
        int32 _predictedDeck{ SeaVoyageSimulation::kPlayerShip }; ///< 클라이언트: `_selfPose` 의 좌표가 놓인 갑판
        PROPERTY( Transient )
        float32 _trimDelta{ 0.0f }; ///< 지난 `clearCrewRequests` 뒤 이쪽이 돌린 돛(클라이언트가 올린다)
        PROPERTY( RuntimeState )
        float32 _sailTrim{ 0.5f };
        PROPERTY( Transient )
        uint8 _bReady : 1;
        PROPERTY( Transient )
        uint8 _bAnchorToggled : 1;
        PROPERTY( RuntimeState )
        uint8 _bAnchored : 1; ///< 닻을 내렸다. 걸음마다 규칙에 넘기므로 싣는다
        PROPERTY( Transient )
        uint8 _bInputServed : 1; ///< 클라이언트: 호스트가 내 조작을 받았다(마지막 표본)
        PROPERTY( Transient )
        uint8 _bOtherWalking : 1; ///< 클라이언트: 남의 걷기가 플레이어를 움직인다(마지막 표본). 예측할 수 없어 표본을 따른다
    };
} // namespace sw

#include "pch.h"

#include "Core/Hash/Hash.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommand.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulationTestAccess.h"
#include "Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSTestWorld.h"
#include "Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSUnitIDTestAccess.h"

SW_TEST_FILE_BEGIN( TestRTSSimulation )

// RTSSimulationTest — RTS 월드: 짜인 한 판(채취 · 생산 · 건설 · 무리 공격 이동 · 안개)의 동작 요약이 고정값과 같고,
// 중간에 상태를 쓰고 읽은 월드가 끊김 없이 돈 월드와 같은 요약을 낸다. 월드 안의 상태 묶음(시야 · 버킷 · 흐름장)을 옮길 때 동작이 그대로인지 묶는다. 키트 Game_RealTimeStrategy(nogpu).

namespace
{
    // RTSSimulation 의 PROPERTY( NoSave ) 칸 이름
    constexpr const char* kFieldStepCount = "_stepCount";

    sw::RTSStepCount getStepCount( const sw::RTSSimulation& world )
    {
        return sw::test::ReflectedFieldRead::readReference<sw::RTSStepCount>( world, kFieldStepCount );
    }

    constexpr const utf8* kUnitXML = R"(
  <Unit id="minerals" name="minerals" type="Resource" resource="Minerals" amount="1500" footprint="1"/>
  <Unit id="command_center" name="command_center" type="Building" hp="1500" armor="1" footprint="4" depot="true" provides="10" producedBy="worker" buildTime="75" sight="10"><Cost resource="Minerals" amount="400"/></Unit>
  <Unit id="supply_depot" name="supply_depot" type="Building" hp="500" armor="1" footprint="2" provides="8" producedBy="worker" buildTime="25" sight="6"><Cost resource="Minerals" amount="100"/></Unit>
  <Unit id="worker" name="worker" hp="60" speed="2.8" radius="0.35" damage="5" range="0.2" cooldown="1.1" worker="true" producedBy="command_center" supply="1" buildTime="13" gatherTime="2.8" cargo="8" sight="7"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="marine" name="marine" hp="40" speed="2.25" radius="0.35" damage="6" range="4" cooldown="0.86" targets="Ground,Air" producedBy="command_center" supply="1" buildTime="18" sight="7"><Cost resource="Minerals" amount="50"/></Unit>)";

    constexpr int32         kMapSize = 48;
    const sw::hashed_string kResourceMinerals{ "Minerals" };
    const sw::hashed_string kMinerals{ "minerals" };
    const sw::hashed_string kDepot{ "command_center" };
    const sw::hashed_string kSupply{ "supply_depot" };
    const sw::hashed_string kWorker{ "worker" };
    const sw::hashed_string kMarine{ "marine" };

    /** @brief 짜인 한 판입니다. 두 플레이어가 대칭으로 본진 · 일꾼 · 광물 · 해병을 갖는다. */
    struct ScriptedMatch
    {
        sw::optional<sw::RTSSimulation> _world;
        sw::Wallet                _arrWallet[2];
        sw::vector<sw::RTSUnitID> _arrArmy[2];
        sw::vector<sw::RTSUnitID> _arrWorker[2];
        sw::RTSUnitID             _arrDepot[2];

        bool setUp( const sw::RTSCatalog& catalog )
        {
            if ( sw::RTSSimulation::tryEmplace( _world, catalog, kMapSize, kMapSize ) == false )
                return false;
            for ( int32 y = 20; y < 28; ++y )
            {
                _world->setTerrainBlocked( 24, y, true ); // 가운데 벽 — 무리 이동이 돌아간다
            }
            for ( int32 player = 0; player < 2; ++player )
            {
                _arrWallet[player].add( _world->getSettings()._listResource.front(), 600 );
                (void)_world->addPlayer( player, _arrWallet[player], sw::float3{} );
            }
            for ( int32 player = 0; player < 2; ++player )
            {
                const auto at = [player]( float32 x, float32 z )
                { return player == 0 ? sw::float3{ x, 0.0f, z } : sw::float3{ kMapSize - x, 0.0f, kMapSize - z }; };
                _arrDepot[player] = _world->spawnUnit( kDepot, player, at( 4.5f, 4.5f ) );
                for ( int32 index = 0; index < 4; ++index )
                {
                    (void)_world->spawnUnit( kMinerals, sw::RTSSimulation::kNoOwner, at( 12.5f, 3.5f + static_cast<float32>( index ) ) );
                }
                for ( int32 index = 0; index < 4; ++index )
                {
                    _arrWorker[player].push_back( _world->spawnUnit( kWorker, player, at( 9.5f, 3.5f + static_cast<float32>( index ) ) ) );
                }
                for ( int32 index = 0; index < 8; ++index )
                {
                    const int32 gridRow = index / 4;
                    _arrArmy[player].push_back( _world->spawnUnit( kMarine, player, at( 6.5f + static_cast<float32>( index % 4 ), 10.5f + static_cast<float32>( gridRow ) ) ) );
                }
            }
            return _arrDepot[0].isValid() && _arrDepot[1].isValid();
        }

        /** @brief 월드와 빌려 준 지갑을 함께 싣습니다 — 지갑은 월드 밖이라 월드 바이트에 없다(결정성 테스트가 판 전체로 쓴다). */
        SW_DECLARE_STATE_IO( sw::StateReadMode::InPlace )
        {
            io.value( *_world );
            io.value( _arrWallet[0] );
            io.value( _arrWallet[1] );
        }

        /** @brief 정해진 시각에 명령을 내리며 @p seconds 를 진행합니다. @p startSecond 는 이 구간이 시작하는 판 시각(초)입니다. */
        void run( int32 startSecond, int32 seconds )
        {
            for ( int32 second = startSecond; second < startSecond + seconds; ++second )
            {
                for ( int32 player = 0; player < 2; ++player )
                {
                    if ( second == 0 )
                    {
                        const sw::RTSUnitID mineral = _world->findNearestResource( _world->findUnit( _arrWorker[player][0] )->_position, kResourceMinerals, 20.0f );
                        for ( size_t index = 1; index < _arrWorker[player].size(); ++index )
                        {
                            (void)_world->issueGather( _arrWorker[player][index], mineral );
                        }
                        (void)_world->train( _arrDepot[player], kWorker );
                        (void)_world->train( _arrDepot[player], kMarine );
                        const sw::int2 site = player == 0 ? sw::int2{ 3, 12 } : sw::int2{ kMapSize - 5, kMapSize - 14 };
                        (void)_world->issueBuild( _arrWorker[player][0], kSupply, site );
                    }
                    if ( second == 4 )
                        (void)_world->issueGroupMove( _arrArmy[player], sw::float3{ kMapSize * 0.5f, 0.0f, kMapSize * 0.5f }, true );
                    if ( second == 20 )
                        (void)_world->issueGroupMove( _arrArmy[player], _world->findUnit( _arrDepot[1 - player] )->_position, true, true );
                }
                sw::test::RTSTestWorld::runTicks( *_world, 30 );
            }
        }
    };

    struct Digest
    {
        uint64 _value{ 14695981039346656037ull };

        void addBytes( const void* pData, size_t size )
        {
            const uint8* pByte = static_cast<const uint8*>( pData );
            for ( size_t index = 0; index < size; ++index )
            {
                _value ^= pByte[index];
                _value *= 1099511628211ull;
            }
        }
        template <typename T>
        void add( const T& value )
        {
            addBytes( &value, sizeof( value ) );
        }
    };

    /** @brief 공개 조회로만 본 판의 요약입니다. 저장 형식과 상관없어 내부 배치를 옮겨도 그대로여야 한다. */
    uint64 digestMatch( const ScriptedMatch& match )
    {
        Digest                   digest;
        const sw::RTSSimulation& world = *match._world;
        digest.add( getStepCount( world ).getTicks() );
        digest.add( world.getWinningTeam().value_or( sw::kNoTeam ) ); // 요약은 상태 값을 그대로 섞는다. 끝나지 않은 판의 칸 값은 팀 정본의 kNoTeam 이다
        for ( int32 player = 0; player < world.getPlayerCount(); ++player )
        {
            digest.add( world.getBalance( player, kResourceMinerals ) );
            digest.add( world.findPlayer( player )->_supplyUsed );
            digest.add( world.findPlayer( player )->_supplyCap );
            for ( int32 y = 0; y < kMapSize; ++y )
            {
                for ( int32 x = 0; x < kMapSize; ++x )
                {
                    digest.add( world.getVisibility( player, sw::int2{ x, y } ) );
                }
            }
        }
        world.forEachUnit(
            [&]( const sw::RTSUnit& unit )
        {
            digest.add( sw::RTSUnitIDTestAccess::getPacked( unit._id ) );
            digest.add( unit._position._x );
            digest.add( unit._position._z );
            digest.add( unit._hp );
            digest.add( unit._buildProgress );
            digest.add( unit._resourceLeft );
            digest.add( unit._cargoAmount );
            digest.add( static_cast<uint32>( unit._listOrder.size() ) );
            digest.add( static_cast<uint32>( unit._listProduction.size() ) );
            digest.add( world.isVisibleTo( 0, unit ) );
            digest.add( world.isVisibleTo( 1, unit ) );
        } );
        sw::vector<sw::RTSUnitID> listNear;
        sw::RTSSimulationTestAccess::queryUnits( world, sw::float3{ kMapSize * 0.5f, 0.0f, kMapSize * 0.5f }, 10.0f, listNear );
        for ( const sw::RTSUnitID& unitID : listNear )
        {
            digest.add( sw::RTSUnitIDTestAccess::getPacked( unitID ) );
        }
        return digest._value;
    }

    /** @brief `RTSSimulation::writeState` 의 형식으로 작은 판(8x8, 플레이어 하나, 슬롯 하나 또는 둘)을 꾸밉니다. 칸마다 맞는 값을 기본으로 두고 한 칸씩 망가뜨립니다. */
    struct RTSFixture
    {
        static constexpr int32 kSize = 8;

        sw::hashed_string             _defID{ "marine" };
        sw::vector<sw::hashed_string> _listProduction{};
        sw::hashed_string             _orderBuildID{};
        sw::vector<uint32>            _listFreeSlot{};
        sw::int2                      _cell{ -1, -1 };
        uint64                        _idPacked{ sw::RTSUnitIDTestAccess::getPacked( sw::RTSUnitID::make( 0, 1 ) ) };
        uint32                        _generation{ 1 };
        float32                       _hp{ 40.0f };
        float32                       _buildProgress{ 1.0f };
        float32                       _gatherTimer{ 0.0f };
        float32                       _arriveRadius{ 0.0f };
        sw::optional<uint64>          _lastUnderAttackAlert{};
        uint64                        _stepTicks{ 10 };
        int32                         _owner{ 0 };
        int32                         _resourceLeft{ 0 };
        int32                         _cargoAmount{ 0 };
        int32                         _supplyReserved{ 0 };
        int32                         _team{ 0 };
        int32                         _supplyUsed{ 1 };
        int32                         _winningTeam{ -1 };
        uint8                         _terrain{ SW_FALSE };
        uint8                         _visibility{ 0 };
        uint8                         _bAlive{ SW_TRUE };
        uint8                         _bFlowField{ SW_FALSE };
        uint8                         _bWithOrder{ SW_FALSE };
        uint8                         _bDeadSecondSlot{ SW_FALSE };
        uint8                         _bMatchOver{ SW_FALSE };

        static void writeDeadSlot( sw::Archive& outArchive )
        {
            outArchive << static_cast<uint32>( 1 );
            sw::StateIO::writeName( outArchive, sw::hashed_string{} );
            outArchive << static_cast<uint32>( 0 );
            outArchive << static_cast<uint32>( 0 );
            writeUnitProperties( outArchive, sw::int2{ -1, -1 }, 0, 0.0f, 1.0f, 0.0f, -1, 0, 0, 0, SW_FALSE );
        }

        static void writeUnitProperties( sw::Archive& outArchive, const sw::int2& cell, uint64 idPacked, float32 hp, float32 buildProgress, float32 gatherTimer, int32 owner, int32 resourceLeft, int32 cargoAmount, int32 supplyReserved, uint8 bAlive )
        {
            outArchive << sw::float3{ 1.5f, 0.0f, 1.5f };
            outArchive << sw::float3{};
            outArchive << sw::float3{};
            sw::StateIOTestAccess::writeInt2( outArchive, cell );
            outArchive << idPacked;
            for ( int32 linked = 0; linked < 4; ++linked )
            {
                outArchive << static_cast<uint64>( 0 );
            }
            outArchive << hp;
            outArchive << 0.0f;
            outArchive << buildProgress;
            outArchive << 0.0f;
            outArchive << gatherTimer;
            outArchive << owner;
            outArchive << resourceLeft;
            outArchive << cargoAmount;
            outArchive << supplyReserved;
            outArchive << static_cast<int32>( 0 ); // 처치 수
            outArchive << sw::string_view{}; // 나르는 자원 없음
            outArchive << static_cast<uint8>( sw::RTSGatherPhase::ToResource );
            outArchive << bAlive;
            outArchive << static_cast<uint8>( SW_FALSE );
            outArchive << static_cast<uint8>( SW_FALSE );
            outArchive << 0.0f; // 초무기 충전
            outArchive << static_cast<uint8>( sw::RTSStance::Aggressive );
            outArchive << static_cast<uint64>( 0 );         // 타고 있는 건물 · 수송
            outArchive << static_cast<uint8>( SW_FALSE );   // 열린 성문
        }

        bool readInto( sw::RTSSimulation& inoutWorld ) const
        {
            sw::Archive written;
            written << kSize;
            written << kSize;
            written << sw::vector<uint8>( sw::MathUtil::multiplySize( kSize, kSize ), _terrain );
            written << sw::vector<uint8>( sw::MathUtil::multiplySize( kSize, kSize ), static_cast<uint8>( SW_FALSE ) ); // 물
            written << static_cast<uint32>( _bDeadSecondSlot != SW_FALSE ? 2 : 1 );
            written << _generation;
            sw::StateIO::writeName( written, _defID );
            written << static_cast<uint32>( _bWithOrder != SW_FALSE ? 1 : 0 );
            if ( _bWithOrder != SW_FALSE )
            {
                sw::StateIO::writeName( written, _orderBuildID );
                written << sw::float3{ 2.5f, 0.0f, 2.5f };
                sw::StateIOTestAccess::writeInt2( written, sw::int2{ -1, -1 } );
                written << static_cast<uint64>( 0 );
                written << _arriveRadius;
                written << static_cast<uint8>( sw::RTSOrderType::Move );
                written << _bFlowField;
                written << sw::float3{}; // 순찰의 반대쪽 끝
            }
            written << static_cast<uint32>( _listProduction.size() );
            for ( const sw::hashed_string& productionID : _listProduction )
            {
                sw::StateIO::writeName( written, productionID );
            }
            writeUnitProperties( written, _cell, _idPacked, _hp, _buildProgress, _gatherTimer, _owner, _resourceLeft, _cargoAmount, _supplyReserved, _bAlive );
            if ( _bDeadSecondSlot != SW_FALSE )
                writeDeadSlot( written );
            written << static_cast<uint32>( _listFreeSlot.size() );
            for ( const uint32 slot : _listFreeSlot )
            {
                written << slot;
            }
            written << static_cast<uint32>( 1 );
            written << sw::float3{};
            written << _supplyUsed;
            written << static_cast<int32>( 0 );
            written << _team;
            written << static_cast<uint8>( _lastUnderAttackAlert.has_value() ? SW_TRUE : SW_FALSE );
            if ( _lastUnderAttackAlert.has_value() )
                written << *_lastUnderAttackAlert;
            written << static_cast<uint8>( SW_FALSE );
            written << static_cast<uint8>( SW_FALSE );
            sw::StateIO::writeName( written, sw::hashed_string{} ); // 진영
            written << static_cast<uint32>( 0 );                    // 끝낸 연구
            written << 0.0f;                                        // 첩보원이 끊은 전력
            written << static_cast<uint32>( 1 );
            written << sw::vector<uint8>( kSize * kSize, _visibility );
            written << 0.0f;
            sw::StateIOTestAccess::writeFixedTimestep( written, sw::FixedTimestep{ 0.05f, 0.25f } );
            written << _stepTicks;
            written << _winningTeam;
            written << _bMatchOver;
            return sw::StateBytesTestUtil::readFrom( written, inoutWorld );
        }
    };

    constexpr const utf8* kSeededXML = R"(
  <Unit id="minerals" name="minerals" type="Resource" resource="Minerals" amount="60" footprint="1"/>
  <Unit id="geyser" name="geyser" type="Resource" resource="Gas" amount="500" footprint="2" needsExtractor="true"/>
  <Unit id="hall" name="hall" type="Building" hp="1500" armor="1" footprint="3" depot="true" provides="60" producedBy="worker" buildTime="4"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="supply_depot" name="supply_depot" type="Building" hp="300" footprint="2" provides="8" producedBy="worker" buildTime="2"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="bunker" name="bunker" type="Building" hp="600" footprint="2" garrison="2" producedBy="worker" buildTime="2"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="refinery" name="refinery" type="Building" extractor="true" hp="400" footprint="2" producedBy="worker" buildTime="2"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="market" name="market" type="Building" market="true" hp="500" footprint="2" producedBy="worker" buildTime="2"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="plant" name="plant" type="Building" hp="400" footprint="2" power="100" producedBy="worker" buildTime="2"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="silo" name="silo" type="Building" hp="600" footprint="2" power="-60" blastDamage="60" blastRadius="2" chargeTime="2" producedBy="worker" buildTime="2"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="gate" name="gate" type="Building" wall="true" gate="true" hp="400" footprint="2" producedBy="worker" buildTime="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="wall" name="wall" type="Building" wall="true" hp="200" footprint="1" producedBy="worker" buildTime="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="shipyard" name="shipyard" type="Building" hp="400" footprint="2" producedBy="worker" buildTime="2"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" worker="true" hp="60" speed="3" damage="3" producedBy="hall" supply="1" buildTime="1" gatherTime="0.5" cargo="8"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="marine" name="marine" infantry="true" hp="60" speed="3" radius="0.35" damage="6" range="4" cooldown="0.86" targets="Ground,Air" producedBy="hall" supply="1" buildTime="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="knight" name="knight" hp="120" speed="3" damage="10" producedBy="hall" requires="castle_age" supply="2" buildTime="1"><Cost resource="Minerals" amount="50"/><Cost resource="Gas" amount="20"/></Unit>
  <Unit id="hero" name="hero" hero="true" hp="300" speed="3" damage="12" auraRadius="5" auraDamageBonus="0.25" producedBy="hall" buildTime="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="engineer" name="engineer" infantry="true" capturer="true" hp="300" speed="3" producedBy="hall" supply="1" buildTime="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="spy" name="spy" infantry="true" spy="true" hp="300" speed="3" producedBy="hall" supply="1" buildTime="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="apc" name="apc" hp="150" speed="3" garrison="2" producedBy="hall" supply="1" buildTime="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="gunship" name="gunship" air="true" hp="120" speed="4" damage="8" range="4" targets="Ground,Air" producedBy="hall" supply="2" buildTime="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="gunboat" name="gunboat" naval="true" hp="150" speed="2.5" damage="8" range="5" producedBy="shipyard" supply="1" buildTime="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="weapons" name="weapons" type="Research" producedBy="hall" buildTime="1" damageBonus="2" armorBonus="1" rangeBonus="0.5" sightBonus="1" speedBonus="0.1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="castle_age" name="castle_age" type="Research" producedBy="hall" buildTime="1" age="true"><Cost resource="Minerals" amount="50"/></Unit>)";

    /** @brief 씨앗 하나로 두 플레이어의 명령을 뽑아 돌리는 판입니다. 첫머리(`runOpening`)가 명령 종류를 모두 한 번씩 내고, 그 뒤는 난수가 고릅니다. */
    struct SeededMatch
    {
        static constexpr int32  kSize             = 40;
        static constexpr size_t kCommandTypeCount = static_cast<size_t>( sw::RTSCommandType::Count );

        sw::optional<sw::RTSSimulation> _world;
        sw::Wallet                      _arrWallet[2];
        sw::DeterministicRandom32       _random{};
        sw::RTSUnitID                   _arrHall[2];
        sw::RTSUnitID                   _arrBunker[2];
        sw::RTSUnitID                   _arrMarket[2];
        sw::RTSUnitID                   _arrSilo[2];
        sw::RTSUnitID                   _arrGate[2];
        sw::RTSUnitID                   _arrExtractor[2];
        sw::RTSUnitID                   _arrMineral[2];
        sw::RTSUnitID                   _arrEngineer[2];
        sw::RTSUnitID                   _arrSpy[2];
        sw::RTSUnitID                   _arrHero[2];
        sw::vector<sw::RTSUnitID>       _arrWorker[2];
        sw::vector<sw::RTSUnitID>       _arrMarine[2];
        int32                           _arrAcceptedCount[kCommandTypeCount]{}; ///< 명령 종류마다 받은 유닛 수

        /** @brief 플레이어 1 의 자리는 플레이어 0 의 점대칭입니다. */
        static sw::float3 at( int32 player, float32 x, float32 z )
        {
            return player == 0 ? sw::float3{ x, 0.0f, z } : sw::float3{ static_cast<float32>( kSize ) - x, 0.0f, static_cast<float32>( kSize ) - z };
        }

        bool setUp( const sw::RTSCatalog& catalog, uint32 seed )
        {
            if ( sw::RTSSimulation::tryEmplace( _world, catalog, kSize, kSize ) == false )
                return false;
            _random.setSeed( seed );
            for ( int32 y = 17; y < 23; ++y )
            {
                for ( int32 x = 17; x < 23; ++x )
                {
                    _world->setWater( x, y ); // 가운데 호수
                }
            }
            for ( int32 y = 12; y < 17; ++y )
            {
                _world->setTerrainBlocked( 28, y, true );
            }
            for ( int32 player = 0; player < 2; ++player )
            {
                for ( const sw::hashed_string& resource : _world->getSettings()._listResource )
                {
                    _arrWallet[player].add( resource, 5000 );
                }
                (void)_world->addPlayer( player, _arrWallet[player], at( player, 4.5f, 4.5f ) );
            }
            bool bAllPlaced = true;
            for ( int32 player = 0; player < 2; ++player )
            {
                const int32 kNoOwner = sw::RTSSimulation::kNoOwner;
                const auto  spawn      = [this, player, &bAllPlaced]( const utf8* pID, int32 owner, float32 x, float32 z )
                {
                    const sw::RTSUnitID unitID = _world->spawnUnit( sw::hashed_string( pID ), owner, at( player, x, z ) );
                    bAllPlaced                 = bAllPlaced && unitID.isValid();
                    return unitID;
                };
                _arrHall[player]   = spawn( "hall", player, 4.5f, 4.5f );
                _arrBunker[player] = spawn( "bunker", player, 10.5f, 4.5f );
                _arrMarket[player] = spawn( "market", player, 14.5f, 4.5f );
                (void)spawn( "plant", player, 4.5f, 10.5f );
                _arrSilo[player] = spawn( "silo", player, 8.5f, 10.5f );
                _arrGate[player] = spawn( "gate", player, 18.5f, 8.5f );
                (void)spawn( "wall", player, 20.5f, 8.5f );
                (void)spawn( "geyser", kNoOwner, 4.5f, 14.5f );
                _arrExtractor[player] = spawn( "refinery", player, 4.5f, 14.5f );
                for ( int32 index = 0; index < 4; ++index )
                {
                    _arrMineral[player] = spawn( "minerals", kNoOwner, 1.5f, 4.5f + static_cast<float32>( index ) );
                    _arrWorker[player].push_back( spawn( "worker", player, 7.5f + static_cast<float32>( index ), 2.5f ) );
                }
                for ( int32 index = 0; index < 7; ++index )
                {
                    _arrMarine[player].push_back( spawn( "marine", player, 9.5f + static_cast<float32>( index ), 7.5f ) );
                }
                (void)spawn( "apc", player, 12.5f, 13.5f );
                (void)spawn( "gunship", player, 13.5f, 14.5f );
                (void)spawn( "gunboat", player, 18.5f, 19.5f );
                _arrHero[player]     = spawn( "hero", player, 14.5f, 12.5f );
                _arrEngineer[player] = spawn( "engineer", player, 24.5f, 37.5f ); // 상대의 교역소 옆
                _arrSpy[player]      = spawn( "spy", player, 31.5f, 38.0f );      // 상대의 본진 쪽
            }
            return bAllPlaced;
        }

        SW_DECLARE_STATE_IO( sw::StateReadMode::InPlace )
        {
            io.value( *_world );
            io.value( _arrWallet[0] );
            io.value( _arrWallet[1] );
        }

        uint64 computeStateHash() const
        {
            sw::Archive written;
            writeState( written );
            return sw::Hash::compute( written.getData(), static_cast<size_t>( written.getSize() ) );
        }

        void send( int32 player, const sw::RTSCommand& command )
        {
            _arrAcceptedCount[static_cast<size_t>( command._type )] += _world->applyCommand( player, command );
        }

        /** @brief 유닛 하나에 종류만 있는 명령을 냅니다. 나머지 칸은 @p command 에 채워 넘깁니다. */
        void send( int32 player, sw::RTSCommandType type, sw::RTSUnitID unitID, sw::RTSCommand command = {} )
        {
            command._type     = type;
            command._listUnit = { unitID };
            send( player, command );
        }

        void runOpening()
        {
            for ( int32 player = 0; player < 2; ++player )
            {
                const sw::vector<sw::RTSUnitID>& listMarine = _arrMarine[player];
                const auto                       smart      = [this, player]( sw::RTSUnitID unitID, sw::RTSUnitID targetID )
                {
                    sw::RTSCommand command;
                    command._targetID = targetID;
                    command._target   = _world->findUnit( targetID )->_position;
                    send( player, sw::RTSCommandType::Smart, unitID, command );
                };
                const auto train = [this, player]( const utf8* pID )
                {
                    sw::RTSCommand command;
                    command._defID = sw::hashed_string( pID );
                    send( player, sw::RTSCommandType::Train, _arrHall[player], command );
                };
                smart( listMarine[0], _arrBunker[player] );
                smart( _arrWorker[player][0], _arrExtractor[player] );
                smart( _arrWorker[player][1], _arrMineral[player] );
                smart( _arrWorker[player][2], _arrMineral[player] );
                smart( _arrEngineer[player], _arrMarket[1 - player] );
                smart( _arrSpy[player], _arrHall[1 - player] );
                train( "weapons" );
                train( "castle_age" );
                train( "worker" );
                train( "marine" );
                send( player, sw::RTSCommandType::CancelTrain, _arrHall[player] );

                sw::RTSCommand build;
                build._defID = sw::hashed_string( "supply_depot" );
                if ( _world->tryGetBuildSite( build._defID, at( player, 12.5f, 17.5f ), 0, 8, build._cell ) )
                    send( player, sw::RTSCommandType::Build, _arrWorker[player][3], build );

                sw::RTSCommand point;
                point._target = at( player, 9.5f, 13.5f );
                send( player, sw::RTSCommandType::Rally, _arrHall[player], point );
                send( player, sw::RTSCommandType::Patrol, _arrHero[player], point );
                sw::RTSCommand stance;
                stance._stance = sw::RTSStance::Defensive;
                send( player, sw::RTSCommandType::Stance, listMarine[1], stance );
                send( player, sw::RTSCommandType::Hold, listMarine[1] );
                send( player, sw::RTSCommandType::Stop, listMarine[2] );
                sw::RTSCommand formation;
                formation._type        = sw::RTSCommandType::GroupMove;
                formation._listUnit    = { listMarine[3], listMarine[4], listMarine[5], listMarine[6] };
                formation._target      = at( player, 14.5f, 16.5f );
                formation._bAttackMove = SW_TRUE;
                formation._bFormation  = SW_TRUE;
                send( player, formation );
                send( player, sw::RTSCommandType::Gate, _arrGate[player] );
                sw::RTSCommand trade;
                trade._defID          = _world->getSettings()._listResource.front();
                trade._boughtResource = _world->getSettings()._listResource.back();
                send( player, sw::RTSCommandType::Trade, _arrMarket[player], trade );
            }
            runSteps( 80 ); // 4 초 — 해병이 벙커에 타고 초무기 충전(2 초)이 끝난다
            for ( int32 player = 0; player < 2; ++player )
            {
                send( player, sw::RTSCommandType::Unload, _arrBunker[player] );
                sw::RTSCommand launch;
                launch._target = at( player, 25.5f, 32.5f );
                send( player, sw::RTSCommandType::Launch, _arrSilo[player], launch );
            }
        }

        /** @brief 명령 종류를 받을 수 있는 유닛인지입니다. 아무 유닛이나 고르면 거절만 쌓인다. */
        static bool canReceive( sw::RTSCommandType type, const sw::RTSUnit& unit )
        {
            switch ( type )
            {
                case sw::RTSCommandType::Build:
                    return unit._pDef->_bWorker;
                case sw::RTSCommandType::Train:
                case sw::RTSCommandType::CancelTrain:
                case sw::RTSCommandType::Rally:
                    return unit._pDef->_bDepot;
                case sw::RTSCommandType::Launch:
                    return unit._pDef->isSuperweapon();
                case sw::RTSCommandType::Unload:
                    return unit._pDef->_garrisonCapacity > 0;
                case sw::RTSCommandType::Gate:
                    return unit._pDef->_bGate;
                case sw::RTSCommandType::Trade:
                    return unit._pDef->_bMarket;
                case sw::RTSCommandType::Smart:
                case sw::RTSCommandType::GroupMove:
                case sw::RTSCommandType::Hold:
                case sw::RTSCommandType::Stop:
                case sw::RTSCommandType::Patrol:
                case sw::RTSCommandType::Stance:
                case sw::RTSCommandType::Count:
                    return unit.isMobile();
            }
            return false;
        }

        void sendRandom( int32 player )
        {
            static constexpr const utf8* kArrBuildID[] = { "hall", "supply_depot", "bunker", "refinery", "market", "plant", "silo", "gate", "wall", "shipyard" };
            static constexpr const utf8* kArrTrainID[] = { "worker", "marine", "knight", "hero", "engineer", "spy", "apc", "gunship" };
            static constexpr int32       kMaxPick      = 8; // 흐름장을 쓰는 무리(`flowFieldGroupSize` 6)도 나온다

            sw::RTSCommand command;
            command._type = static_cast<sw::RTSCommandType>( _random.nextInt( 0, static_cast<int32>( kCommandTypeCount ) - 1 ) );
            sw::vector<sw::RTSUnitID> listCandidate;
            _world->collectUnits( [&command, player]( const sw::RTSUnit& unit )
            { return unit._owner == player && canReceive( command._type, unit ); }, listCandidate );
            if ( listCandidate.empty() )
                return;
            const int32 candidateCount = static_cast<int32>( listCandidate.size() );
            const int32 first          = _random.nextInt( 0, candidateCount - 1 );
            const int32 pickCount      = _random.nextInt( 1, sw::MathUtil::min( kMaxPick, candidateCount ) );
            for ( int32 index = 0; index < pickCount; ++index )
            {
                command._listUnit.push_back( listCandidate[static_cast<size_t>( ( first + index ) % candidateCount )] );
            }
            command._target._x   = _random.nextRange( 1.0f, static_cast<float32>( kSize - 1 ) );
            command._target._z   = _random.nextRange( 1.0f, static_cast<float32>( kSize - 1 ) );
            command._bQueue      = _random.nextChance( 0.25f ) ? SW_TRUE : SW_FALSE;
            command._bAttackMove = _random.nextChance( 0.5f ) ? SW_TRUE : SW_FALSE;
            command._bFormation  = _random.nextChance( 0.5f ) ? SW_TRUE : SW_FALSE;
            command._stance      = static_cast<sw::RTSStance>( _random.nextInt( 0, static_cast<int32>( sw::RTSStance::Count ) - 1 ) );
            if ( command._type == sw::RTSCommandType::Smart && _random.nextChance( 0.7f ) )
            {
                sw::vector<sw::RTSUnitID> listTarget;
                _world->collectUnits( []( const sw::RTSUnit& unit )
                { return unit.isContained() == false; }, listTarget );
                command._targetID = listTarget[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( listTarget.size() ) - 1 ) )];
                command._target   = _world->findUnit( command._targetID )->_position;
            }
            if ( command._type == sw::RTSCommandType::Build )
            {
                command._defID = sw::hashed_string( kArrBuildID[_random.nextInt( 0, static_cast<int32>( SW_COUNT_OF( kArrBuildID ) ) - 1 )] );
                if ( _world->tryGetBuildSite( command._defID, _world->findUnit( command._listUnit.front() )->_position, 1, 10, command._cell ) == false )
                    return;
            }
            if ( command._type == sw::RTSCommandType::Train )
                command._defID = sw::hashed_string( kArrTrainID[_random.nextInt( 0, static_cast<int32>( SW_COUNT_OF( kArrTrainID ) ) - 1 )] );
            if ( command._type == sw::RTSCommandType::Trade )
            {
                command._defID          = _world->getSettings()._listResource.back();
                command._boughtResource = _world->getSettings()._listResource.front();
            }
            send( player, command );
        }

        void runSteps( int32 stepCount )
        {
            for ( int32 step = 0; step < stepCount; ++step )
            {
                _world->stepOnce();
            }
        }

        /** @brief 첫머리 뒤로 1/4 초마다 두 플레이어가 명령 하나씩을 내며 @p turnCount 번 돌고, 돌 때마다의 상태 해시를 돌려줍니다. */
        sw::vector<uint64> run( int32 turnCount )
        {
            runOpening();
            sw::vector<uint64> listHash;
            listHash.push_back( computeStateHash() );
            for ( int32 turn = 0; turn < turnCount; ++turn )
            {
                sendRandom( 0 );
                sendRandom( 1 );
                runSteps( 5 );
                listHash.push_back( computeStateHash() );
            }
            return listHash;
        }
    };

    /** @brief 두 팀이 보급고 하나 · 해병 하나씩 갖고, 해병이 서로의 보급고를 맞대칭 자리에서 친다. 두 보급고가 같은 걸음에 무너진다. */
    struct MutualDestruction
    {
        sw::optional<sw::RTSSimulation> _world;
        sw::Wallet        _arrWallet[2];

        bool setUp( const sw::RTSCatalog& catalog )
        {
            if ( sw::RTSSimulation::tryEmplace( _world, catalog, kMapSize, kMapSize ) == false )
                return false;
            for ( int32 player = 0; player < 2; ++player )
            {
                (void)_world->addPlayer( player, _arrWallet[player], sw::float3{} );
            }
            // 보급고 0 은 x 4..6, 보급고 1 은 x 20..22 를 덮는다. 해병은 겨누는 보급고 가장자리에서 같은 거리(2.5)에 선다.
            const sw::RTSUnitID depot0  = _world->spawnUnit( kSupply, 0, sw::float3{ 4.5f, 0.0f, 4.5f } );
            const sw::RTSUnitID depot1  = _world->spawnUnit( kSupply, 1, sw::float3{ 20.5f, 0.0f, 4.5f } );
            const sw::RTSUnitID marine0 = _world->spawnUnit( kMarine, 0, sw::float3{ 17.5f, 0.0f, 5.0f } );
            const sw::RTSUnitID marine1 = _world->spawnUnit( kMarine, 1, sw::float3{ 8.5f, 0.0f, 5.0f } );
            return sw::RTSSimulationTestAccess::issueAttack( *_world, marine0, depot1 ) == sw::RTSCommandResult::Ok && sw::RTSSimulationTestAccess::issueAttack( *_world, marine1, depot0 ) == sw::RTSCommandResult::Ok;
        }

        /** @brief 판이 끝날 때까지(넉넉히 200 초 상한) 고정 걸음으로 돌립니다. */
        void runUntilOver()
        {
            for ( int32 step = 0; step < 4000 && _world->isMatchEnded() == false; ++step )
            {
                (void)_world->update( sw::GameSeconds{ 0.05f }, 1.0f );
            }
        }
    };
} // namespace

/**
 * @brief [RTSSimulationTest] 짜인 한 판의 동작 요약(시간 · 자원 · 보급 · 안개 · 유닛 위치 · 체력 · 명령 · 이웃 조회)이 고정값과 같다 — 월드 내부를 옮겨도 동작은 그대로다
 */
SW_TEST_CASE( RTSSimulationTest, ScriptedMatchDigestIsPinned )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    ScriptedMatch match;
    SW_REQUIRE_TRUE( match.setUp( catalog ) );
    match.run( 0, 40 );
    // 판이 실제로 돌았는지 먼저 본다 — 싸움(체력이 준 유닛) · 죽음 · 채취(지갑) · 안개(본 적 있는 칸)
    int32 damagedCount = 0;
    match._world->forEachUnit( [&]( const sw::RTSUnit& unit )
    { damagedCount += unit._hp < unit._pDef->_hp ? 1 : 0; } );
    int32 exploredCount = 0;
    for ( int32 y = 0; y < kMapSize; ++y )
    {
        for ( int32 x = 0; x < kMapSize; ++x )
        {
            exploredCount += match._world->getVisibility( 0, sw::int2{ x, y } ) != sw::FogVisibility::Unexplored ? 1 : 0;
        }
    }
    SW_EXPECT_TRUE( damagedCount > 0 );
    SW_EXPECT_TRUE( match._world->getBalance( 0, kResourceMinerals ) != 600 );
    SW_EXPECT_TRUE( 0 < exploredCount && exploredCount < kMapSize * kMapSize );
    // 고정값은 Release(MSVC · Clang 같은 빌드 설정)에서 잡았다. 동작을 일부러 바꾼 커밋만 값을 다시 적는다(마지막: 대형 이동 · 태세 · 막힌 성벽 부수기 · 부동소수점 축약 끄기가 든 뒤 두 번 돌려 같은 값을 확인하고 다시 적었다).
    SW_EXPECT_EQUAL( 5938110323951545524ull, digestMatch( match ) );
}

/**
 * @brief [RTSSimulationTest] 20 초에 쓴 상태를 읽은 월드는 쓴 월드와 같은 요약을 내고, 같은 바이트를 읽은 두 월드는 이어 돌아도 같다(흐름장을 쓰던 무리 이동 포함)
 * @details 읽은 쪽은 경로를 다시 구하므로(`readState`) 끊김 없이 돈 판과 이어서 같을 필요는 없다 — 읽기 자체가 결정적인지만 묶는다.
 */
SW_TEST_CASE( RTSSimulationTest, StateRoundTripContinuesTheSameMatch )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    ScriptedMatch straight;
    SW_REQUIRE_TRUE( straight.setUp( catalog ) );
    straight.run( 0, 20 );

    sw::Archive written;
    straight._world->writeState( written );
    ScriptedMatch restored;
    SW_REQUIRE_TRUE( restored.setUp( catalog ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored._world->readState( reading ) );
    for ( int32 player = 0; player < 2; ++player )
    {
        sw::Archive walletWritten;
        straight._arrWallet[player].writeState( walletWritten );
        sw::Archive walletReading( walletWritten.getData(), walletWritten.getSize() );
        SW_REQUIRE_TRUE( restored._arrWallet[player].readState( walletReading ) );
    }
    SW_EXPECT_EQUAL( digestMatch( straight ), digestMatch( restored ) );

    ScriptedMatch again;
    SW_REQUIRE_TRUE( again.setUp( catalog ) );
    sw::Archive readingAgain( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( again._world->readState( readingAgain ) );
    for ( int32 player = 0; player < 2; ++player )
    {
        again._arrWallet[player] = restored._arrWallet[player];
    }
    restored.run( 20, 20 );
    again.run( 20, 20 );
    SW_EXPECT_EQUAL( digestMatch( restored ), digestMatch( again ) );
}

/**
 * @brief [RTSSimulationTest] 결함: 유닛의 주인과 플레이어의 팀이 배열을 바로 찌르는 번호인데 범위를 보지 않아 꾸민 바이트 하나로 범위 밖을 읽고 썼다. 빈 슬롯 목록은 살아 있는 슬롯을 내주어 유닛을 덮어쓰게 했다. 거절하고 월드를 둔다
 */
SW_TEST_CASE( RTSSimulationTest, ReadStateRefusesOutOfRangeIndices )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    sw::RTSSimulation world( catalog, RTSFixture::kSize, RTSFixture::kSize );
    sw::Wallet wallet;
    SW_REQUIRE_EQUAL( 0, world.addPlayer( 0, wallet, sw::float3{} ) );

    const RTSFixture    valid;
    const sw::RTSUnitID unitID = sw::RTSUnitID::make( 0, 1 );
    SW_REQUIRE_TRUE( valid.readInto( world ) );
    SW_REQUIRE_TRUE( world.findUnit( unitID ) != nullptr );

    RTSFixture ownerOutside = valid;
    ownerOutside._owner     = 1;
    SW_EXPECT_FALSE( ownerOutside.readInto( world ) );

    RTSFixture ownerNegative = valid;
    ownerNegative._owner     = -2;
    SW_EXPECT_FALSE( ownerNegative.readInto( world ) );

    RTSFixture teamOutside = valid;
    teamOutside._team      = 1;
    SW_EXPECT_FALSE( teamOutside.readInto( world ) );

    RTSFixture teamNegative = valid;
    teamNegative._team      = -1;
    SW_EXPECT_FALSE( teamNegative.readInto( world ) );

    RTSFixture winnerOutside   = valid;
    winnerOutside._winningTeam = 1;
    SW_EXPECT_FALSE( winnerOutside.readInto( world ) );

    RTSFixture winnerNegative   = valid;
    winnerNegative._winningTeam = -2;
    SW_EXPECT_FALSE( winnerNegative.readInto( world ) );

    RTSFixture winnerWithoutEnd   = valid; // 이긴 팀이 있으면 판은 끝난 것이다
    winnerWithoutEnd._winningTeam = 0;
    SW_EXPECT_FALSE( winnerWithoutEnd.readInto( world ) );

    RTSFixture matchOverNotFlag  = valid;
    matchOverNotFlag._bMatchOver = 2;
    SW_EXPECT_FALSE( matchOverNotFlag.readInto( world ) );

    RTSFixture freeAlive    = valid;
    freeAlive._listFreeSlot = { 0 };
    SW_EXPECT_FALSE( freeAlive.readInto( world ) );

    RTSFixture freeOutside    = valid;
    freeOutside._listFreeSlot = { 1 };
    SW_EXPECT_FALSE( freeOutside.readInto( world ) );

    RTSFixture freeRepeated       = valid;
    freeRepeated._bDeadSecondSlot = SW_TRUE;
    freeRepeated._listFreeSlot    = { 1, 1 };
    SW_EXPECT_FALSE( freeRepeated.readInto( world ) );

    RTSFixture freeDead       = valid;
    freeDead._bDeadSecondSlot = SW_TRUE;
    freeDead._listFreeSlot    = { 1 };
    SW_EXPECT_TRUE( freeDead.readInto( world ) ); // 죽어 비운 슬롯은 내줄 수 있다

    RTSFixture idElsewhere = valid;
    idElsewhere._idPacked  = sw::RTSUnitIDTestAccess::getPacked( sw::RTSUnitID::make( 3, 1 ) );
    SW_EXPECT_FALSE( idElsewhere.readInto( world ) );

    RTSFixture idOldGeneration = valid;
    idOldGeneration._idPacked  = sw::RTSUnitIDTestAccess::getPacked( sw::RTSUnitID::make( 0, 2 ) );
    SW_EXPECT_FALSE( idOldGeneration.readInto( world ) );

    SW_EXPECT_TRUE( world.findUnit( unitID ) != nullptr );
    SW_EXPECT_NEAR( 40.0f, world.findUnit( unitID )->_hp, 1.0e-5f );
    SW_EXPECT_FALSE( world.getWinningTeam().has_value() );
}

/**
 * @brief [RTSSimulationTest] 결함: 마지막 두 팀이 같은 걸음에 함께 탈락하면 남은 팀이 0 이라 이긴 팀이 정해지지 않았고, 판이 끝나지 않았다. 이긴 팀 없이 끝난 판(무승부)이 되고, 같은 판을 돌린 두 월드(락스텝 두 프로세스)가 같은 바이트를 내며, 쓰고 읽어도 무승부다
 */
SW_TEST_CASE( RTSSimulationTest, LastTeamsFallingTogetherEndInDraw )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    MutualDestruction first;
    MutualDestruction second;
    SW_REQUIRE_TRUE( first.setUp( catalog ) );
    SW_REQUIRE_TRUE( second.setUp( catalog ) );
    first.runUntilOver();
    second.runUntilOver();

    SW_REQUIRE_TRUE( first._world->isMatchEnded() );
    SW_EXPECT_FALSE( first._world->getWinningTeam().has_value() );
    SW_EXPECT_TRUE( first._world->findPlayer( 0 )->_bDefeated != SW_FALSE && first._world->findPlayer( 1 )->_bDefeated != SW_FALSE );

    sw::Archive firstBytes;
    sw::Archive secondBytes;
    first._world->writeState( firstBytes );
    second._world->writeState( secondBytes );
    SW_REQUIRE_EQUAL( firstBytes.getSize(), secondBytes.getSize() );
    SW_EXPECT_TRUE( sw::Memory::compare( firstBytes.getData(), secondBytes.getData(), firstBytes.getSize() ) == 0 );

    MutualDestruction restored;
    SW_REQUIRE_TRUE( restored.setUp( catalog ) );
    sw::Archive reading( firstBytes.getData(), firstBytes.getSize() );
    SW_REQUIRE_TRUE( restored._world->readState( reading ) );
    SW_EXPECT_TRUE( restored._world->isMatchEnded() );
    SW_EXPECT_FALSE( restored._world->getWinningTeam().has_value() );
}

/**
 * @brief [RTSSimulationTest] 결함: 유닛과 명령의 값 범위를 보지 않았다. 최대를 넘거나 음수인 체력 · 진행 · 양, 격자 밖 건물, 없는 정의, 상한을 넘는 생산 줄, 깨진 안개 · 지형 · 표시, 지금 걸음보다 뒤의 공격 알림 걸음을 거절하고 월드를 둔다
 */
SW_TEST_CASE( RTSSimulationTest, ReadStateRefusesOutOfRangeValues )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    sw::RTSSimulation world( catalog, RTSFixture::kSize, RTSFixture::kSize );
    sw::Wallet wallet;
    SW_REQUIRE_EQUAL( 0, world.addPlayer( 0, wallet, sw::float3{} ) );

    RTSFixture valid;
    valid._bWithOrder     = SW_TRUE;
    valid._orderBuildID   = kSupply;
    valid._arriveRadius   = 1.0f;
    valid._listProduction = { kMarine };
    SW_REQUIRE_TRUE( valid.readInto( world ) );

    RTSFixture hpOver = valid;
    hpOver._hp        = 41.0f;
    SW_EXPECT_FALSE( hpOver.readInto( world ) );

    RTSFixture hpNegative = valid;
    hpNegative._hp        = -1.0f;
    SW_EXPECT_FALSE( hpNegative.readInto( world ) );

    RTSFixture progressOver     = valid;
    progressOver._buildProgress = 1.5f;
    SW_EXPECT_FALSE( progressOver.readInto( world ) );

    RTSFixture progressNegative     = valid;
    progressNegative._buildProgress = -0.5f;
    SW_EXPECT_FALSE( progressNegative.readInto( world ) );

    RTSFixture resourceNegative    = valid;
    resourceNegative._resourceLeft = -1;
    SW_EXPECT_FALSE( resourceNegative.readInto( world ) );

    RTSFixture cargoNegative   = valid;
    cargoNegative._cargoAmount = -1;
    SW_EXPECT_FALSE( cargoNegative.readInto( world ) );

    RTSFixture supplyNegative      = valid;
    supplyNegative._supplyReserved = -1;
    SW_EXPECT_FALSE( supplyNegative.readInto( world ) );

    RTSFixture gatherNegative   = valid;
    gatherNegative._gatherTimer = -1.0f;
    SW_EXPECT_FALSE( gatherNegative.readInto( world ) );

    RTSFixture buildingOutside = valid;
    buildingOutside._defID     = kSupply;
    buildingOutside._hp        = 100.0f;
    buildingOutside._cell      = sw::int2{ 99, 0 };
    SW_EXPECT_FALSE( buildingOutside.readInto( world ) );

    RTSFixture orderUnknown    = valid;
    orderUnknown._orderBuildID = "nothing";
    SW_EXPECT_FALSE( orderUnknown.readInto( world ) );

    RTSFixture orderRadius    = valid;
    orderRadius._arriveRadius = -1.0f;
    SW_EXPECT_FALSE( orderRadius.readInto( world ) );

    RTSFixture orderFlowField  = valid;
    orderFlowField._bFlowField = 2;
    SW_EXPECT_FALSE( orderFlowField.readInto( world ) );

    RTSFixture productionUnknown      = valid;
    productionUnknown._listProduction = { "nothing" };
    SW_EXPECT_FALSE( productionUnknown.readInto( world ) );

    RTSFixture productionOver      = valid;
    productionOver._listProduction = sw::vector<sw::hashed_string>( 6, kMarine ); // 설정의 상한은 5 이다
    SW_EXPECT_FALSE( productionOver.readInto( world ) );

    RTSFixture visibilityBroken  = valid;
    visibilityBroken._visibility = 3;
    SW_EXPECT_FALSE( visibilityBroken.readInto( world ) );

    RTSFixture terrainBroken = valid;
    terrainBroken._terrain   = 2;
    SW_EXPECT_FALSE( terrainBroken.readInto( world ) );

    RTSFixture supplyUsedNegative  = valid;
    supplyUsedNegative._supplyUsed = -1;
    SW_EXPECT_FALSE( supplyUsedNegative.readInto( world ) );

    RTSFixture alertNow            = valid;
    alertNow._lastUnderAttackAlert = alertNow._stepTicks;
    SW_EXPECT_TRUE( alertNow.readInto( world ) );

    RTSFixture alertLater            = valid;
    alertLater._lastUnderAttackAlert = alertLater._stepTicks + 1; // 지금 걸음보다 뒤에 알렸을 수 없다
    SW_EXPECT_FALSE( alertLater.readInto( world ) );

    const sw::RTSUnit* pUnit = world.findUnit( sw::RTSUnitID::make( 0, 1 ) );
    SW_REQUIRE_TRUE( pUnit != nullptr );
    SW_EXPECT_EQUAL( kMarine, pUnit->_pDef->_id );
    SW_EXPECT_EQUAL( size_t( 1 ), pUnit->_listProduction.size() );
}

/** @brief [RTSSimulationTest] 8 배속은 30 fps 에서도 8 배다 — 배속을 곱한 델타가 프레임 상한(0.25 초)에 잘리면 7.5 배가 된다. 돌려준 진행 시간은 월드 시각과 같다(감사 K-6) */
SW_TEST_CASE( RTSSimulationTest, KillsPromoteUnitsAndRaiseDamage )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits(
        catalog, R"(<Unit id="gunner" name="gunner" hp="200" speed="2" damage="100" range="5" cooldown="0.5" sight="8"><Cost resource="Minerals" amount="50"/></Unit><Unit id="dummy" name="dummy" hp="50" speed="1" sight="2"><Cost resource="Minerals" amount="50"/></Unit>)",
        "Minerals,Gas", R"(veteranKills="2" veteranMaxRank="1" veteranDamageBonus="0.5")" ) );
    SW_EXPECT_EQUAL( int32( 0 ), catalog.getRules().computeVeteranRank( 1 ) );
    SW_EXPECT_EQUAL( int32( 1 ), catalog.getRules().computeVeteranRank( 9 ) ); // 최고 계급에서 멈춘다

    sw::optional<sw::RTSSimulation> world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 24, 24 ) );
    sw::Wallet arrWallet[2];
    for ( int32 player = 0; player < 2; ++player )
    {
        (void)world->addPlayer( player, arrWallet[player], sw::float3{} );
    }
    const sw::RTSUnitID gunner = world->spawnUnit( sw::hashed_string( "gunner" ), 0, sw::float3{ 8.5f, 0.0f, 8.5f } );
    (void)world->spawnUnit( sw::hashed_string( "dummy" ), 1, sw::float3{ 11.5f, 0.0f, 8.5f } );
    (void)world->spawnUnit( sw::hashed_string( "dummy" ), 1, sw::float3{ 11.5f, 0.0f, 9.5f } );
    sw::test::RTSTestWorld::runTicks( *world, 300 );

    const sw::RTSUnit* pGunner = world->findUnit( gunner );
    SW_REQUIRE_TRUE( pGunner != nullptr );
    SW_EXPECT_EQUAL( int32( 2 ), pGunner->_kills );
    SW_EXPECT_EQUAL( int32( 1 ), catalog.getRules().computeVeteranRank( pGunner->_kills ) );
}

SW_TEST_CASE( RTSSimulationTest, SpeedScaleKeepsStepRatio )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    sw::RTSSimulation world( catalog, kMapSize, kMapSize );

    float32 advanced = 0.0f;
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        advanced += world.update( sw::GameSeconds{ 1.0f / 30.0f }, 8.0f );
    }
    const float32 step = world.getSettings()._fixedStep;
    SW_EXPECT_NEAR( 8.0f, world.getElapsed().count(), step + 1.0e-3f );
    SW_EXPECT_NEAR( world.getElapsed().count(), advanced, 1.0e-3f );
}

/** @brief [RTSSimulationTest] 규칙(`<Rules>`) 없는 유닛 카탈로그는 로드가 실패하고, 칸이 빠진 규칙 줄도 거절된다 — 월드가 C++ 기본값으로 열리지 않는다(감사 K-4) */
SW_TEST_CASE( RTSSimulationTest, CatalogWithoutRulesIsRefused )
{
    SW_EXPECT_LOG( "RTSCatalog.ResourceUnknown" );
    SW_EXPECT_LOG( "Xml.RequiredElementMissing" );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    sw::RTSCatalog bare;
    SW_EXPECT_FALSE( bare.loadFromDetachedText( R"(<RTSCatalog supplyMax="200"><Unit id="minerals" name="minerals" type="Resource" resource="Minerals" amount="1500" footprint="1"/></RTSCatalog>)", "RTSSimulationTest" ) );
    sw::RTSCatalog partial;
    SW_EXPECT_FALSE( partial.loadFromDetachedText( R"(<RTSCatalog supplyMax="200"><Rules fixedStep="0.05"/><Unit id="minerals" name="minerals" type="Resource" resource="Minerals" amount="1500" footprint="1"/></RTSCatalog>)", "RTSSimulationTest" ) );
}

/** @brief [RTSSimulationTest] 공격 이동(A + 클릭): 싸울 수 있는 유닛은 `AttackMove` 명령을 받고 쉬프트 입력은 뒤에 붙는다. 건물과 없는 유닛은 거절한다. */
SW_TEST_CASE( RTSSimulationTest, AttackMoveOrdersFightersAndRefusesBuildings )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    ScriptedMatch match;
    SW_REQUIRE_TRUE( match.setUp( catalog ) );
    const sw::RTSUnitID marine = match._arrArmy[0][0];
    const sw::float3    first{ 20.0f, 0.0f, 12.0f };
    const sw::float3    second{ 20.0f, 0.0f, 30.0f };

    SW_REQUIRE_TRUE( match._world->issueAttackMove( marine, first ) == sw::RTSCommandResult::Ok );
    SW_REQUIRE_TRUE( match._world->issueAttackMove( marine, second, true ) == sw::RTSCommandResult::Ok );
    const sw::RTSUnit* pMarine = match._world->findUnit( marine );
    SW_REQUIRE_NOT_NULL( pMarine );
    SW_REQUIRE_EQUAL( size_t( 2 ), pMarine->_listOrder.size() );
    SW_EXPECT_TRUE( pMarine->_listOrder.front()._type == sw::RTSOrderType::AttackMove );
    SW_EXPECT_NEAR( first._z, pMarine->_listOrder.front()._target._z, 0.001f );
    SW_EXPECT_NEAR( second._z, pMarine->_listOrder.back()._target._z, 0.001f );

    // 쉬프트 없이 내리면 앞의 명령을 지우고 그것 하나만 남는다
    SW_REQUIRE_TRUE( match._world->issueAttackMove( marine, second ) == sw::RTSCommandResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), pMarine->_listOrder.size() );

    SW_EXPECT_TRUE( match._world->issueAttackMove( match._arrDepot[0], first ) == sw::RTSCommandResult::CannotDo ); // 건물은 움직이지 못한다
    SW_EXPECT_TRUE( match._world->issueAttackMove( sw::RTSUnitID{}, first ) == sw::RTSCommandResult::InvalidUnit );
}

/** @brief [RTSSimulationTest] 생산 취소는 대기열의 마지막 것을 빼고 그 비용을 돌려준다. 빈 대기열과 없는 건물은 false 다. */
SW_TEST_CASE( RTSSimulationTest, CancelTrainRefundsTheLastQueuedUnit )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    ScriptedMatch match;
    SW_REQUIRE_TRUE( match.setUp( catalog ) );
    const sw::RTSUnitID     depot    = match._arrDepot[0];
    const sw::hashed_string minerals = match._world->getSettings()._listResource.front();
    const int64             before   = match._arrWallet[0].getBalance( minerals );

    SW_REQUIRE_TRUE( match._world->train( depot, kWorker ) == sw::RTSCommandResult::Ok ); // 50
    SW_REQUIRE_TRUE( match._world->train( depot, kMarine ) == sw::RTSCommandResult::Ok ); // 50
    SW_EXPECT_EQUAL( before - 100, match._arrWallet[0].getBalance( minerals ) );

    // 게임 길과 같다: 입력은 명령 값(`CancelTrain`)으로 `applyCommand` 에 들어간다. 남의 건물은 주인 검사가 거른다.
    sw::RTSCommand cancel;
    cancel._type     = sw::RTSCommandType::CancelTrain;
    cancel._listUnit = { depot };
    SW_REQUIRE_EQUAL( 1, match._world->applyCommand( 0, cancel ) );
    const sw::RTSUnit* pDepot = match._world->findUnit( depot );
    SW_REQUIRE_NOT_NULL( pDepot );
    SW_REQUIRE_EQUAL( size_t( 1 ), pDepot->_listProduction.size() );
    SW_EXPECT_TRUE( pDepot->_listProduction.front() == kWorker ); // 마지막에 넣은 해병이 빠졌다
    SW_EXPECT_EQUAL( before - 50, match._arrWallet[0].getBalance( minerals ) );

    SW_EXPECT_EQUAL( 0, match._world->applyCommand( 1, cancel ) ); // 남의 건물
    SW_EXPECT_EQUAL( size_t( 1 ), pDepot->_listProduction.size() );

    SW_REQUIRE_EQUAL( 1, match._world->applyCommand( 0, cancel ) );
    SW_EXPECT_TRUE( pDepot->_listProduction.empty() );
    SW_EXPECT_EQUAL( before, match._arrWallet[0].getBalance( minerals ) );

    SW_EXPECT_EQUAL( 0, match._world->applyCommand( 0, cancel ) ); // 빈 대기열
    cancel._listUnit = { sw::RTSUnitID{} };
    SW_EXPECT_EQUAL( 0, match._world->applyCommand( 0, cancel ) );
    SW_EXPECT_EQUAL( before, match._arrWallet[0].getBalance( minerals ) ); // 거절은 돈을 건드리지 않는다
}

/**
 * @brief [RTSSimulationTest] 생산 완료는 건물 참조를 쥔 채 유닛을 만든다(`completeProduction` → `spawnUnit`). 새 유닛이 저장소의 청크 경계를 넘어도
 *        앞서 받은 건물 주소는 그대로이고, 생산이 끝난 뒤 읽은 집결지가 새 유닛의 명령에 들어간다. 저장소를 `vector` 로 되돌리면 재할당 뒤 해제된 건물을 읽는다
 */
SW_TEST_CASE( RTSSimulationTest, ProductionAcrossStorageGrowthKeepsHeldUnit )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    sw::RTSSimulation world( catalog, kMapSize, kMapSize );
    sw::Wallet wallet;
    wallet.add( world.getSettings()._listResource.front(), 1000 );
    SW_REQUIRE_EQUAL( 0, world.addPlayer( 0, wallet, sw::float3{} ) );
    const sw::RTSUnitID depotID = world.spawnUnit( kDepot, 0, sw::float3{ 4.5f, 0.0f, 4.5f } );
    SW_REQUIRE_TRUE( depotID.isValid() );

    // 해병 셋 가운데 둘째가 새 청크를 연다: 주인 없는 광물로 첫 청크를 하나 남기고 채운다.
    constexpr size_t kUnitPerChunk = sw::PagedArray<sw::RTSUnit, sw::PagedArraySequence>::kElementPerChunk;
    for ( size_t slot = 1; slot + 1 < kUnitPerChunk; ++slot )
    {
        const int32 cell = static_cast<int32>( slot - 1 );
        SW_REQUIRE_TRUE( world.spawnUnit( kMinerals, sw::RTSSimulation::kNoOwner, sw::float3{ 20.5f + static_cast<float32>( cell % 28 ), 0.0f, 20.5f + static_cast<float32>( cell / 28 ) } ).isValid() );
    }

    const sw::float3 rally{ 12.5f, 0.0f, 4.5f };
    sw::RTSSimulationTestAccess::setRallyPoint( world, depotID, rally );
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_REQUIRE_TRUE( world.train( depotID, kMarine ) == sw::RTSCommandResult::Ok );
    }
    const sw::RTSUnit* pDepot = world.findUnit( depotID );
    SW_REQUIRE_NOT_NULL( pDepot );
    for ( int32 step = 0; step < 1500 && world.countUnits( 0, kMarine, false ) < 3; ++step )
    {
        (void)world.update( sw::GameSeconds{ 0.05f }, 1.0f );
    }
    SW_REQUIRE_EQUAL( 3, world.countUnits( 0, kMarine, false ) );
    SW_EXPECT_TRUE( pDepot == world.findUnit( depotID ) );
    SW_EXPECT_TRUE( pDepot->_listProduction.empty() );
    SW_EXPECT_EQUAL( 0, pDepot->_owner );

    const sw::RTSUnit* pLast = nullptr; // 이번 걸음에 막 나온 해병이라 집결 명령이 아직 남아 있다
    world.forEachUnit( [&pLast]( const sw::RTSUnit& unit )
    {
        const bool bNewer = pLast == nullptr || pLast->_id.index() < unit._id.index();
        if ( unit._pDef->_id == kMarine && bNewer )
            pLast = &unit;
    } );
    SW_REQUIRE_NOT_NULL( pLast );
    SW_EXPECT_TRUE( pLast->_id.index() >= kUnitPerChunk );
    SW_REQUIRE_EQUAL( size_t( 1 ), pLast->_listOrder.size() );
    SW_EXPECT_NEAR( rally._x, pLast->_listOrder.front()._target._x, 0.001f );
    SW_EXPECT_NEAR( rally._z, pLast->_listOrder.front()._target._z, 0.001f );
}

/** @brief [RTSSimulationTest] 다 지은 유닛을 놓을 칸이 없으면 대기열 머리에 남고 완료 알림도 없다. 칸이 나면 다음 걸음에 나온다. 예전에는 유닛 · 비용을 함께 잃었다. */
SW_TEST_CASE( RTSSimulationTest, BlockedSpawnKeepsFinishedUnitQueued )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    sw::RTSSimulation world( catalog, kMapSize, kMapSize );
    // 본진 자리(4..7 칸)만 남기고 땅을 모두 막는다.
    constexpr int32 kDepotFirst = 4;
    constexpr int32 kDepotLast  = 7;
    for ( int32 y = 0; y < kMapSize; ++y )
    {
        for ( int32 x = 0; x < kMapSize; ++x )
        {
            const bool bDepotCell = kDepotFirst <= x && x <= kDepotLast && kDepotFirst <= y && y <= kDepotLast;
            world.setTerrainBlocked( x, y, bDepotCell == false );
        }
    }
    sw::Wallet wallet;
    wallet.add( world.getSettings()._listResource.front(), 1000 );
    SW_REQUIRE_EQUAL( 0, world.addPlayer( 0, wallet, sw::float3{} ) );
    const sw::RTSUnitID depotID = world.spawnUnit( kDepot, 0, sw::float3{ 4.5f, 0.0f, 4.5f } );
    SW_REQUIRE_TRUE( depotID.isValid() );
    SW_REQUIRE_TRUE( world.train( depotID, kMarine ) == sw::RTSCommandResult::Ok );
    const sw::RTSUnit* pDepot = world.findUnit( depotID );
    SW_REQUIRE_NOT_NULL( pDepot );

    sw::test::RTSTestWorld::runTicks( world, 400, sw::GameSeconds{ 0.05f } ); // 생산 18 초를 넘긴다
    SW_EXPECT_EQUAL( 0, world.countUnits( 0, kMarine, false ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), pDepot->_listProduction.size() );
    SW_EXPECT_TRUE( pDepot->_listProduction.front() == kMarine );

    world.setTerrainBlocked( kDepotLast + 1, kDepotFirst, false ); // 본진 옆 한 칸을 연다
    (void)world.update( sw::GameSeconds{ 0.05f }, 1.0f );
    SW_EXPECT_EQUAL( 1, world.countUnits( 0, kMarine, false ) );
    SW_EXPECT_TRUE( pDepot->_listProduction.empty() );
}

/**
 * @brief [RTSSimulationTest] 결정성: 같은 걸음은 같은 바이트를 내고, 쓰고 읽은 판은 끊김 없이 돈 판과 같게 이어 돈다
 * @details 경로는 싣지 않으므로(`readState` 가 다시 구한다) 저장은 앞 절반(생산만 — 움직이는 유닛이 없다) 끝에 두고, 채취 · 건설 · 무리 공격 이동 · 전투는 뒤 절반에 돈다.
 */
SW_TEST_CASE( RTSSimulationTest, WorldDeterminism )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    constexpr int32 kStepCount = 120; // 한 걸음은 10 틱(1/3 초) — 저장은 60 걸음(20 초)
    constexpr int32 kSaveStep  = kStepCount / 2;
    const auto      setup      = [&catalog]( ScriptedMatch& match )
    { return match.setUp( catalog ); };
    const auto step = []( ScriptedMatch& match, int32 stepIndex )
    {
        sw::RTSSimulation& world = *match._world;
        for ( int32 player = 0; player < 2; ++player )
        {
            if ( stepIndex == 0 )
            {
                (void)world.train( match._arrDepot[player], kWorker );
                (void)world.train( match._arrDepot[player], kMarine );
            }
            if ( stepIndex == kSaveStep )
            {
                const sw::RTSUnitID mineral = world.findNearestResource( world.findUnit( match._arrWorker[player][0] )->_position, kResourceMinerals, 20.0f );
                for ( size_t index = 1; index < match._arrWorker[player].size(); ++index )
                {
                    (void)world.issueGather( match._arrWorker[player][index], mineral );
                }
                const sw::int2 site = player == 0 ? sw::int2{ 3, 12 } : sw::int2{ kMapSize - 5, kMapSize - 14 };
                (void)world.issueBuild( match._arrWorker[player][0], kSupply, site );
            }
            if ( stepIndex > kSaveStep && stepIndex % 20 == 0 )
                (void)world.train( match._arrDepot[player], kMarine );
            if ( stepIndex == kSaveStep + 6 )
                (void)world.issueGroupMove( match._arrArmy[player], sw::float3{ kMapSize * 0.5f, 0.0f, kMapSize * 0.5f }, true );
            if ( stepIndex == kSaveStep + 30 )
                (void)world.issueGroupMove( match._arrArmy[player], world.findUnit( match._arrDepot[1 - player] )->_position, true, true );
        }
        sw::test::RTSTestWorld::runTicks( world, 10 );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<ScriptedMatch>( setup, step, kStepCount ) );
}

/**
 * @brief [RTSSimulationTest] 싸우며 몰리는 유닛 300 의 이동은 한 스레드로 돌든 워커로 나누든 걸음마다 상태 바이트가 같다
 */
SW_TEST_CASE( RTSSimulationTest, WorkersGiveTheSameStateBytes )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    ScriptedMatch serial;
    ScriptedMatch worker;
    for ( ScriptedMatch* pMatch : { &serial, &worker } )
    {
        SW_REQUIRE_TRUE( pMatch->setUp( catalog ) );
        for ( int32 player = 0; player < 2; ++player )
        {
            for ( int32 index = 0; index < 144; ++index )
            {
                const float32       x        = 14.0f + 0.5f * static_cast<float32>( index % 12 ); // 몸보다 촘촘해 처음부터 서로 민다
                const float32       z        = 14.0f + 0.5f * static_cast<float32>( index / 12 );
                const sw::float3    position = player == 0 ? sw::float3{ x, 0.0f, z } : sw::float3{ kMapSize - x, 0.0f, kMapSize - z };
                const sw::RTSUnitID marine   = pMatch->_world->spawnUnit( kMarine, player, position );
                SW_REQUIRE_TRUE( marine.isValid() );
                pMatch->_arrArmy[player].push_back( marine );
            }
            SW_REQUIRE_TRUE( pMatch->_world->issueGroupMove( pMatch->_arrArmy[player], sw::float3{ kMapSize * 0.5f, 0.0f, kMapSize * 0.5f }, true ) > 0 );
        }
    }
    for ( int32 stepIndex = 0; stepIndex < 100; ++stepIndex )
    {
        {
            const sw::ScopedParallelForWrapper wrapper{ &sw::ParallelForTestUtil::runSerially };
            serial._world->stepOnce();
        }
        {
            const sw::ScopedParallelForWrapper wrapper{ &sw::ParallelForTestUtil::runOnWorkers };
            worker._world->stepOnce();
        }
        SW_REQUIRE_TRUE( sw::StateBytesTestUtil::hasSameState( *serial._world, *worker._world ) );
    }
    int32 damagedCount = 0;
    serial._world->forEachUnit( [&]( const sw::RTSUnit& unit )
    { damagedCount += unit._hp < unit._pDef->_hp ? 1 : 0; } );
    SW_EXPECT_TRUE( damagedCount > 0 ); // 실제로 만나 싸웠다
}

/**
 * @brief [RTSSimulationTest] 똑같은 자리에 겹친 두 유닛은 가만히 있어도, 같은 곳으로 함께 가도 떨어진다
 * @details 모두가 이동 전 자리를 읽으므로 겹친 둘은 같은 계산을 한다. 슬롯 순서로 방향을 갈라 주지 않으면 끝까지 한 몸으로 다닌다.
 */
SW_TEST_CASE( RTSSimulationTest, StackedUnitsSplitApart )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    for ( const bool bMoving : { false, true } )
    {
        sw::RTSSimulation   world( catalog, kMapSize, kMapSize );
        sw::Wallet          wallet;
        const int32         owner = world.addPlayer( 0, wallet, sw::float3{} );
        const sw::float3    start{ 10.5f, 0.0f, 10.5f };
        const sw::RTSUnitID first  = world.spawnUnit( kMarine, owner, start );
        const sw::RTSUnitID second = world.spawnUnit( kMarine, owner, start );
        SW_REQUIRE_TRUE( first.isValid() && second.isValid() );
        if ( bMoving )
        {
            const sw::float3 goal{ 30.5f, 0.0f, 10.5f };
            SW_REQUIRE_TRUE( sw::RTSSimulationTestAccess::issueMove( world, first, goal ) == sw::RTSCommandResult::Ok );
            SW_REQUIRE_TRUE( sw::RTSSimulationTestAccess::issueMove( world, second, goal ) == sw::RTSCommandResult::Ok );
        }
        for ( int32 stepIndex = 0; stepIndex < 60; ++stepIndex )
        {
            world.stepOnce();
        }
        const float32 distance = sw::float3::getHorizontalDistance( world.findUnit( first )->_position, world.findUnit( second )->_position );
        SW_EXPECT_TRUE( distance > 0.5f ); // 두 반지름의 합은 0.7 이다
    }
}

/**
 * @brief [RTSSimulationTest] 한 점으로 몰린 무리가 앞뒤로 떨지 않는다 — 걸음마다 방향이 뒤집히는 이동이 열에 하나보다 적다
 * @details 함께 밀기만 하면 이웃이 많을수록 지나치게 밀어 이동의 절반이 걸음마다 뒤집힌다(`kMaxCrowdPush` 가 막는다).
 */
SW_TEST_CASE( RTSSimulationTest, PackedCrowdDoesNotJitter )
{
    constexpr const utf8* kRunnerXML = R"(
  <Unit id="runner" name="runner" hp="40" speed="3" radius="0.35" producedBy="runner"><Cost resource="Minerals" amount="50"/></Unit>)";
    constexpr float32     kMoved = 0.005f; // 이보다 짧은 걸음은 멈춘 것으로 본다
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kRunnerXML ) );
    sw::RTSSimulation         world( catalog, 32, 32 );
    sw::Wallet                wallet;
    const int32               owner = world.addPlayer( 0, wallet, sw::float3{} );
    sw::vector<sw::RTSUnitID> listUnit;
    sw::vector<sw::float3>    listPosition;
    for ( int32 index = 0; index < 36; ++index )
    {
        const sw::float3    position{ 5.5f + static_cast<float32>( index % 6 ), 0.0f, 5.5f + static_cast<float32>( index / 6 ) };
        const sw::RTSUnitID runner = world.spawnUnit( sw::hashed_string( "runner" ), owner, position );
        SW_REQUIRE_TRUE( sw::RTSSimulationTestAccess::issueMove( world, runner, sw::float3{ 8.0f, 0.0f, 14.0f } ) == sw::RTSCommandResult::Ok );
        listUnit.push_back( runner );
        listPosition.push_back( position );
    }
    sw::vector<sw::float3> listPreviousMove( listUnit.size(), sw::float3{} );
    int32                  moveCount = 0;
    int32                  flipCount = 0;
    for ( int32 stepIndex = 0; stepIndex < 300; ++stepIndex )
    {
        world.stepOnce();
        for ( size_t index = 0; index < listUnit.size(); ++index )
        {
            const sw::float3  position     = world.findUnit( listUnit[index] )->_position;
            const sw::float3  move         = position - listPosition[index];
            const sw::float3& previousMove = listPreviousMove[index];
            const bool        bMoved       = move.getLength() > kMoved;
            const bool        bFlipped     = bMoved && previousMove.getLength() > kMoved && move._x * previousMove._x + move._z * previousMove._z < 0.0f;
            moveCount += bMoved ? 1 : 0;
            flipCount += bFlipped ? 1 : 0;
            listPreviousMove[index] = move;
            listPosition[index]     = position;
        }
    }
    SW_EXPECT_TRUE( moveCount > 1000 );
    SW_EXPECT_TRUE( flipCount * 10 < moveCount );
}

/**
 * @brief [RTSSimulationTest] 결정성: 같은 씨앗이 뽑은 명령 줄(종류 모두 — 채취 · 건설 · 생산 · 연구 · 교역 · 전투 · 초무기 · 탑승 · 성문 · 점령 · 첩보)을 돌린 두 판은 턴마다 상태 해시가 같고, 씨앗이 다르면 갈린다
 * @details 마지막 해시를 로그로 남긴다. 규칙을 그대로 둔 채 내부만 옮긴 커밋은 앞뒤에서 이 값이 같아야 한다(`ScriptedMatchDigestIsPinned` 가 돌리지 않는 규칙까지 본다).
 */
SW_TEST_CASE( RTSSimulationTest, SeededCommandsGiveTheSameStateHash )
{
    constexpr int32  kTurnCount = 240; // 한 턴 1/4 초 — 60 초
    constexpr uint32 kSeed      = 20261230u;
    sw::RTSCatalog   catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kSeededXML, "Minerals,Gas", R"(tradeSellAmount="50" tradeBuyAmount="40" veteranKills="1" veteranMaxRank="3" veteranDamageBonus="0.1" lowPowerProductionScale="0.5" autoTargetInterval="0.2" spyBlackoutDuration="3")" ) );
    SeededMatch first;
    SeededMatch second;
    SeededMatch other;
    SW_REQUIRE_TRUE( first.setUp( catalog, kSeed ) );
    SW_REQUIRE_TRUE( second.setUp( catalog, kSeed ) );
    SW_REQUIRE_TRUE( other.setUp( catalog, kSeed + 1 ) );
    const sw::vector<uint64> listFirst  = first.run( kTurnCount );
    const sw::vector<uint64> listSecond = second.run( kTurnCount );
    const sw::vector<uint64> listOther  = other.run( kTurnCount );
    SW_REQUIRE_EQUAL( listFirst.size(), listSecond.size() );
    for ( size_t turn = 0; turn < listFirst.size(); ++turn )
    {
        SW_REQUIRE_EQUAL( listFirst[turn], listSecond[turn] ); // 처음 갈린 턴에서 멈춘다
    }
    SW_EXPECT_TRUE( listFirst.back() != listOther.back() );
    for ( const int32 acceptedCount : first._arrAcceptedCount )
    {
        SW_EXPECT_TRUE( acceptedCount > 0 ); // 명령 종류마다 실제로 돌았다
    }
    SW_LOG_INFO_ID( "RTSSimulationTest.SeededStateHash", "[RTSSimulationTest] 씨앗 %# 의 마지막 상태 해시: %#", kSeed, listFirst.back() );
}

/**
 * @brief [RTSSimulationTest] 연구는 건물이 한 번만 하고 끝나면 지정한 유닛의 공격 · 방어에 더해지며, 시대 연구를 끝내야 다음 시대 유닛을 만든다. 다른 진영의 유닛은 만들지 못한다.
 */
SW_TEST_CASE( RTSSimulationTest, ResearchAgesAndFactionsGateProduction )
{
    constexpr const utf8* kTechXML = R"(
  <Unit id="hall" name="hall" type="Building" hp="1000" footprint="3" provides="20" buildTime="10" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="marine" name="marine" hp="40" speed="2" damage="6" range="4" producedBy="hall" buildTime="1" supply="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="knight" name="knight" hp="80" speed="3" damage="10" producedBy="hall" buildTime="1" supply="1" requires="castle_age"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="zealot" name="zealot" hp="80" speed="2" damage="10" producedBy="hall" buildTime="1" supply="1" faction="protoss"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="weapons" name="weapons" type="Research" producedBy="hall" buildTime="2" damageBonus="2" armorBonus="1" affects="marine"><Cost resource="Minerals" amount="100"/></Unit>
  <Unit id="castle_age" name="castle_age" type="Research" producedBy="hall" buildTime="2" age="true"><Cost resource="Minerals" amount="100"/></Unit>
  <Unit id="protoss" name="protoss" type="Research" speedBonus="0.5"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" worker="true" hp="60" speed="2"><Cost resource="Minerals" amount="50"/></Unit>)";
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kTechXML ) );
    sw::optional<sw::RTSSimulation> world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 32, 32 ) );
    sw::Wallet wallet;
    wallet.add( world->getSettings()._listResource.front(), 1000 );
    const int32         player = world->addPlayer( 0, wallet, sw::float3{}, sw::hashed_string( "protoss" ) );
    const sw::RTSUnitID hall   = world->spawnUnit( sw::hashed_string( "hall" ), player, sw::float3{ 4.5f, 0.0f, 4.5f } );
    const sw::RTSUnitID marine = world->spawnUnit( sw::hashed_string( "marine" ), player, sw::float3{ 12.5f, 0.0f, 12.5f } );
    SW_REQUIRE_TRUE( hall.isValid() && marine.isValid() );
    SW_EXPECT_TRUE( world->findPlayer( player )->hasResearched( sw::hashed_string( "protoss" ) ) ); // 진영 시작 보너스
    SW_EXPECT_TRUE( world->train( hall, sw::hashed_string( "knight" ) ) == sw::RTSCommandResult::TechRequired );
    SW_EXPECT_TRUE( world->train( hall, sw::hashed_string( "zealot" ) ) == sw::RTSCommandResult::Ok );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::cancelTrain( *world, hall ) );
    SW_EXPECT_TRUE( world->train( hall, sw::hashed_string( "weapons" ) ) == sw::RTSCommandResult::Ok );
    SW_EXPECT_TRUE( world->train( hall, sw::hashed_string( "weapons" ) ) == sw::RTSCommandResult::CannotDo ); // 대기 중인 연구는 다시 못 넣는다
    SW_EXPECT_TRUE( world->train( hall, sw::hashed_string( "castle_age" ) ) == sw::RTSCommandResult::Ok );
    sw::test::RTSTestWorld::runTicks( *world, 300 );
    SW_EXPECT_EQUAL( world->computeAge( player ), 1 );
    SW_EXPECT_NEAR( world->findUnit( marine )->computeDamage(), 8.0f, 0.001f );
    SW_EXPECT_NEAR( world->findUnit( marine )->computeArmor(), 1.0f, 0.001f );
    SW_EXPECT_NEAR( world->findUnit( marine )->computeSpeed(), 3.0f, 0.001f );
    SW_EXPECT_TRUE( world->train( hall, sw::hashed_string( "knight" ) ) == sw::RTSCommandResult::Ok );
}

/**
 * @brief [RTSSimulationTest] 전력이 모자라면 초무기가 충전되지 않고, 발전소를 더하면 충전이 끝나며, 발사는 범위 안의 적을 치고 다시 충전을 요구한다.
 */
SW_TEST_CASE( RTSSimulationTest, PowerGatesSuperweaponCharge )
{
    constexpr const utf8* kSiloXML = R"(
  <Unit id="silo" name="silo" type="Building" hp="800" footprint="2" power="-60" blastDamage="100" blastRadius="3" chargeTime="1" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="plant" name="plant" type="Building" hp="500" footprint="2" power="100" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="marine" name="marine" hp="40" speed="2" producedBy="silo"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" worker="true" hp="60" speed="2"><Cost resource="Minerals" amount="50"/></Unit>)";
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kSiloXML ) );
    sw::optional<sw::RTSSimulation> world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 32, 32 ) );
    sw::Wallet          arrWallet[2];
    const int32         owner = world->addPlayer( 0, arrWallet[0], sw::float3{} );
    const int32         enemy = world->addPlayer( 1, arrWallet[1], sw::float3{} );
    const sw::RTSUnitID silo  = world->spawnUnit( sw::hashed_string( "silo" ), owner, sw::float3{ 4.5f, 0.0f, 4.5f } );
    const sw::RTSUnitID foe   = world->spawnUnit( sw::hashed_string( "marine" ), enemy, sw::float3{ 25.0f, 0.0f, 25.0f } );
    SW_REQUIRE_TRUE( silo.isValid() && foe.isValid() );
    sw::test::RTSTestWorld::runTicks( *world, 60 );
    SW_EXPECT_TRUE( world->findPlayer( owner )->isLowPower() );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::launchSuperweapon( *world, silo, sw::float3{ 25.0f, 0.0f, 25.0f } ) == sw::RTSCommandResult::CannotDo );
    SW_REQUIRE_TRUE( world->spawnUnit( sw::hashed_string( "plant" ), owner, sw::float3{ 10.5f, 0.0f, 4.5f } ).isValid() );
    sw::test::RTSTestWorld::runTicks( *world, 60 );
    SW_EXPECT_TRUE( world->findPlayer( owner )->isLowPower() == false );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::launchSuperweapon( *world, silo, sw::float3{ 25.0f, 0.0f, 25.0f } ) == sw::RTSCommandResult::Ok );
    SW_EXPECT_TRUE( world->findUnit( foe ) == nullptr );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::launchSuperweapon( *world, silo, sw::float3{ 25.0f, 0.0f, 25.0f } ) == sw::RTSCommandResult::CannotDo );
}

/** @brief [RTSSimulationTest] 전력을 쓰는 포탑은 전력이 모자라면 사거리 안의 적을 치지 않고, 발전소를 더하면 친다. */
SW_TEST_CASE( RTSSimulationTest, LowPowerTurretHoldsItsFire )
{
    constexpr const utf8* kTurretXML = R"(
  <Unit id="laser_turret" name="laser_turret" type="Building" hp="300" footprint="2" damage="16" range="6" cooldown="0.8" power="-50" producedBy="worker" sight="9"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="plant" name="plant" type="Building" hp="500" footprint="2" power="100" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="depot" name="depot" type="Building" hp="200" footprint="2" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" worker="true" hp="60" speed="2"><Cost resource="Minerals" amount="50"/></Unit>)";
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kTurretXML ) );
    sw::optional<sw::RTSSimulation> world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 32, 32 ) );
    sw::Wallet  arrWallet[2];
    const int32 owner = world->addPlayer( 0, arrWallet[0], sw::float3{} );
    const int32 enemy = world->addPlayer( 1, arrWallet[1], sw::float3{} );
    SW_REQUIRE_TRUE( world->spawnUnit( sw::hashed_string( "laser_turret" ), owner, sw::float3{ 8.5f, 0.0f, 8.5f } ).isValid() );
    const sw::RTSUnitID target = world->spawnUnit( sw::hashed_string( "depot" ), enemy, sw::float3{ 8.5f, 0.0f, 12.5f } );
    SW_REQUIRE_TRUE( target.isValid() );
    sw::test::RTSTestWorld::runTicks( *world, 120 ); // 쿨다운 0.8 초의 두 배 넘게
    SW_EXPECT_TRUE( world->findPlayer( owner )->isLowPower() );
    SW_REQUIRE_NOT_NULL( world->findUnit( target ) );
    SW_EXPECT_NEAR( 200.0f, world->findUnit( target )->_hp, 0.001f );

    SW_REQUIRE_TRUE( world->spawnUnit( sw::hashed_string( "plant" ), owner, sw::float3{ 20.5f, 0.0f, 8.5f } ).isValid() );
    sw::test::RTSTestWorld::runTicks( *world, 120 );
    SW_EXPECT_FALSE( world->findPlayer( owner )->isLowPower() );
    const sw::RTSUnit* pTarget = world->findUnit( target );
    SW_EXPECT_TRUE( pTarget == nullptr || pTarget->_hp < 200.0f );
}

/** @brief [RTSSimulationTest] 채취하던 일꾼을 빈 땅으로 보내면 잔액이 늘지 않고, 광물을 가리키면 짐(8)만큼씩 는다. */
SW_TEST_CASE( RTSSimulationTest, SmartCommandStopsAndStartsGathering )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    sw::RTSSimulation world( catalog, kMapSize, kMapSize );
    sw::Wallet        wallet;
    SW_REQUIRE_EQUAL( 0, world.addPlayer( 0, wallet, sw::float3{} ) );
    SW_REQUIRE_TRUE( world.spawnUnit( kDepot, 0, sw::float3{ 4.5f, 0.0f, 4.5f } ).isValid() );
    const sw::RTSUnitID mineral = world.spawnUnit( kMinerals, sw::RTSSimulation::kNoOwner, sw::float3{ 12.5f, 0.0f, 4.5f } );
    const sw::RTSUnitID worker  = world.spawnUnit( kWorker, 0, sw::float3{ 9.5f, 0.0f, 4.5f } );
    SW_REQUIRE_TRUE( mineral.isValid() && worker.isValid() );
    SW_REQUIRE_TRUE( world.issueGather( worker, mineral ) == sw::RTSCommandResult::Ok );

    sw::RTSCommand smart;
    smart._type     = sw::RTSCommandType::Smart;
    smart._listUnit = { worker };
    smart._target   = sw::float3{ 12.5f, 0.0f, 14.5f }; // 빈 땅
    SW_REQUIRE_EQUAL( 1, world.applyCommand( 0, smart ) );
    sw::test::RTSTestWorld::runTicks( world, 300 );
    SW_EXPECT_EQUAL( int64( 0 ), wallet.getBalance( kResourceMinerals ) );

    smart._target   = sw::float3{ 12.5f, 0.0f, 4.5f };
    smart._targetID = mineral;
    SW_REQUIRE_EQUAL( 1, world.applyCommand( 0, smart ) );
    sw::test::RTSTestWorld::runTicks( world, 1200 );
    SW_EXPECT_TRUE( wallet.getBalance( kResourceMinerals ) >= 8 );
}

/**
 * @brief [RTSSimulationTest] 순찰은 두 끝을 되풀이해 오가고, 대형 이동은 유닛마다 다른 자리를 주며, 영웅은 하나만 만든다.
 */
SW_TEST_CASE( RTSSimulationTest, PatrolFormationAndSingleHero )
{
    constexpr const utf8* kOrderXML = R"(
  <Unit id="hall" name="hall" type="Building" hp="1000" footprint="3" provides="20" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="hero" name="hero" hero="true" hp="100" speed="4" producedBy="hall" buildTime="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="scout" name="scout" hp="40" speed="4" producedBy="hall"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" worker="true" hp="60" speed="2"><Cost resource="Minerals" amount="50"/></Unit>)";
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kOrderXML ) );
    sw::optional<sw::RTSSimulation> world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 32, 32 ) );
    sw::Wallet wallet;
    wallet.add( world->getSettings()._listResource.front(), 1000 );
    const int32         player = world->addPlayer( 0, wallet, sw::float3{} );
    const sw::RTSUnitID hall   = world->spawnUnit( sw::hashed_string( "hall" ), player, sw::float3{ 20.5f, 0.0f, 20.5f } );
    const sw::RTSUnitID scout  = world->spawnUnit( sw::hashed_string( "scout" ), player, sw::float3{ 4.5f, 0.0f, 4.5f } );
    const sw::RTSUnitID other  = world->spawnUnit( sw::hashed_string( "scout" ), player, sw::float3{ 4.5f, 0.0f, 6.5f } );
    SW_REQUIRE_TRUE( hall.isValid() && scout.isValid() && other.isValid() );
    SW_EXPECT_TRUE( world->train( hall, sw::hashed_string( "hero" ) ) == sw::RTSCommandResult::Ok );
    SW_EXPECT_TRUE( world->train( hall, sw::hashed_string( "hero" ) ) == sw::RTSCommandResult::CannotDo );
    SW_REQUIRE_TRUE( world->issuePatrol( scout, sw::float3{ 12.5f, 0.0f, 4.5f } ) == sw::RTSCommandResult::Ok );
    sw::test::RTSTestWorld::runTicks( *world, 450 );
    SW_EXPECT_TRUE( world->findUnit( scout )->isIdle() == false ); // 15 초 뒤에도 순찰은 끝나지 않는다
    (void)world->issueGroupMove( sw::vector<sw::RTSUnitID>{ scout, other }, sw::float3{ 10.5f, 0.0f, 12.5f }, false, false, true );
    const sw::float3 first  = world->findUnit( scout )->findOrder()->_target;
    const sw::float3 second = world->findUnit( other )->findOrder()->_target;
    SW_EXPECT_TRUE( sw::float3::getHorizontalDistance( first, second ) > 1.0f );
}

/**
 * @brief [RTSSimulationTest] 건물 · 수송의 정원을 지키고, 벙커의 보병은 안에서 쏘며, 수송이 부서지면 함께 죽고, 성문은 유닛이 서 있으면 닫히지 않는다.
 */
SW_TEST_CASE( RTSSimulationTest, GarrisonTransportAndGate )
{
    constexpr const utf8* kHoldXML = R"(
  <Unit id="bunker" name="bunker" type="Building" hp="300" footprint="2" garrison="1" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="apc" name="apc" hp="100" speed="3" garrison="2" producedBy="bunker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="silo" name="silo" type="Building" hp="800" footprint="2" blastDamage="1000" blastRadius="1" chargeTime="1" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="marine" name="marine" infantry="true" hp="40" speed="3" damage="5" range="6" cooldown="0.5" producedBy="bunker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="dummy" name="dummy" hp="400" speed="1" producedBy="bunker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="gate" name="gate" type="Building" wall="true" gate="true" hp="600" footprint="2" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="wall" name="wall" type="Building" wall="true" hp="400" footprint="1" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" worker="true" hp="60" speed="2"><Cost resource="Minerals" amount="50"/></Unit>)";
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kHoldXML ) );
    sw::optional<sw::RTSSimulation> world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 32, 32 ) );
    sw::Wallet  arrWallet[2];
    const int32 owner = world->addPlayer( 0, arrWallet[0], sw::float3{} );
    const int32 enemy = world->addPlayer( 1, arrWallet[1], sw::float3{} );
    const auto  spawn = [&world]( const utf8* pID, int32 player, float32 x, float32 z )
    { return world->spawnUnit( sw::hashed_string( pID ), player, sw::float3{ x, 0.0f, z } ); };
    const sw::RTSUnitID bunker = spawn( "bunker", owner, 4.5f, 4.5f );
    const sw::RTSUnitID marine = spawn( "marine", owner, 4.5f, 7.5f );
    const sw::RTSUnitID second = spawn( "marine", owner, 3.5f, 7.5f );
    SW_REQUIRE_TRUE( sw::RTSSimulationTestAccess::issueStance( *world, second, sw::RTSStance::Passive ) == sw::RTSCommandResult::Ok ); // 밖의 해병은 쏘지 않는다
    SW_REQUIRE_TRUE( sw::RTSSimulationTestAccess::issueEnter( *world, marine, bunker ) == sw::RTSCommandResult::Ok );
    sw::test::RTSTestWorld::runTicks( *world, 90 );
    SW_EXPECT_EQUAL( world->findUnit( bunker )->_listPassenger.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::issueEnter( *world, second, bunker ) == sw::RTSCommandResult::CannotDo ); // 정원
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::issueMove( *world, marine, sw::float3{ 10.0f, 0.0f, 10.0f } ) == sw::RTSCommandResult::CannotDo );
    const sw::RTSUnitID foe = spawn( "dummy", enemy, 10.5f, 4.5f );
    sw::test::RTSTestWorld::runTicks( *world, 60 );
    SW_EXPECT_TRUE( world->findUnit( foe )->_hp <= 390.0f ); // 안에서 두 번 넘게 쐈다

    sw::optional<sw::RTSSimulation> restored;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( restored, catalog, 32, 32 ) );
    (void)restored->addPlayer( 0, arrWallet[0], sw::float3{} );
    (void)restored->addPlayer( 1, arrWallet[1], sw::float3{} );
    const sw::RTSUnitID gate = spawn( "gate", owner, 20.5f, 20.5f );
    SW_REQUIRE_TRUE( gate.isValid() );
    const sw::int2 gateCell = world->findUnit( gate )->_cell;
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::toggleGate( *world, gate ) == sw::RTSCommandResult::Ok );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::canPlaceBuilding( *world, sw::hashed_string( "wall" ), gateCell ) == false ); // 열려 있어도 건물은 못 놓는다
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::roundTrips( *world, *restored ) );
    SW_EXPECT_EQUAL( restored->findUnit( bunker )->_listPassenger.size(), size_t{ 1 } );
    const sw::RTSUnitID walker = spawn( "marine", owner, 21.0f, 21.0f );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::toggleGate( *world, gate ) == sw::RTSCommandResult::CannotDo ); // 문 자리에 서 있다
    SW_REQUIRE_TRUE( sw::RTSSimulationTestAccess::issueMove( *world, walker, sw::float3{ 26.0f, 0.0f, 21.0f } ) == sw::RTSCommandResult::Ok );
    sw::test::RTSTestWorld::runTicks( *world, 120 );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::toggleGate( *world, gate ) == sw::RTSCommandResult::Ok );
    SW_EXPECT_EQUAL( sw::RTSSimulationTestAccess::unloadAll( *world, bunker ), 1 );
    SW_EXPECT_TRUE( world->findUnit( marine )->isContained() == false );

    const sw::RTSUnitID transport = spawn( "apc", owner, 12.5f, 12.5f );
    const sw::RTSUnitID silo      = spawn( "silo", enemy, 26.5f, 4.5f );
    SW_REQUIRE_TRUE( sw::RTSSimulationTestAccess::issueEnter( *world, second, transport ) == sw::RTSCommandResult::Ok );
    sw::test::RTSTestWorld::runTicks( *world, 180 );
    SW_REQUIRE_TRUE( world->findUnit( transport )->_listPassenger.size() == 1 );
    SW_REQUIRE_TRUE( sw::RTSSimulationTestAccess::launchSuperweapon( *world, silo, world->findUnit( transport )->_position ) == sw::RTSCommandResult::Ok );
    SW_EXPECT_TRUE( world->findUnit( transport ) == nullptr );
    SW_EXPECT_TRUE( world->findUnit( second ) == nullptr );
}

/** @brief [RTSSimulationTest] 성벽에 막혀 닿지 못하는 목표를 고른 유닛은 벽을 부수고 들어간다. */
SW_TEST_CASE( RTSSimulationTest, AttackersBreakTheBlockingWall )
{
    constexpr const utf8* kWallXML = R"(
  <Unit id="hall" name="hall" type="Building" hp="200" footprint="2" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="wall" name="wall" type="Building" wall="true" hp="40" footprint="1" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="fighter" name="fighter" hp="400" speed="3" damage="20" range="1" cooldown="0.5" sight="10" producedBy="hall"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" worker="true" hp="60" speed="2"><Cost resource="Minerals" amount="50"/></Unit>)";
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kWallXML, "Minerals" ) );
    sw::optional<sw::RTSSimulation> world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 16, 16 ) );
    sw::Wallet  arrWallet[2];
    const int32 owner = world->addPlayer( 0, arrWallet[0], sw::float3{} );
    const int32 enemy = world->addPlayer( 1, arrWallet[1], sw::float3{} );
    for ( int32 x = 0; x < 16; ++x )
    {
        SW_REQUIRE_TRUE( world->spawnUnit( sw::hashed_string( "wall" ), enemy, sw::float3{ static_cast<float32>( x ) + 0.5f, 0.0f, 8.5f } ).isValid() );
    }
    const sw::RTSUnitID hall    = world->spawnUnit( sw::hashed_string( "hall" ), enemy, sw::float3{ 8.0f, 0.0f, 12.0f } );
    const sw::RTSUnitID fighter = world->spawnUnit( sw::hashed_string( "fighter" ), owner, sw::float3{ 8.5f, 0.0f, 4.5f } );
    SW_REQUIRE_TRUE( world->issueAttackMove( fighter, sw::float3{ 8.0f, 0.0f, 12.0f }, false ) == sw::RTSCommandResult::Ok );
    sw::test::RTSTestWorld::runTicks( *world, 900 );
    const sw::RTSUnit* pHall = world->findUnit( hall );
    SW_EXPECT_TRUE( pHall == nullptr || pHall->_hp < 200.0f ); // 벽 너머까지 갔다
}

/**
 * @brief [RTSSimulationTest] 공병은 적 건물과 그 생산을 빼앗고, 첩보원은 본진에서 자원을 훔치고 발전소에서 전력을 잠깐 끊는다.
 */
SW_TEST_CASE( RTSSimulationTest, CaptureAndInfiltrate )
{
    constexpr const utf8* kSpyXML = R"(
  <Unit id="hall" name="hall" type="Building" hp="1000" footprint="2" depot="true" provides="20" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="plant" name="plant" type="Building" hp="500" footprint="2" power="100" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="trooper" name="trooper" hp="40" speed="3" producedBy="hall" buildTime="30" supply="1"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="engineer" name="engineer" infantry="true" capturer="true" hp="40" speed="3" producedBy="hall"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="spy" name="spy" infantry="true" spy="true" hp="30" speed="3" producedBy="hall"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" worker="true" hp="60" speed="2"><Cost resource="Minerals" amount="50"/></Unit>)";
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kSpyXML, "Minerals,Gas", R"(spyStealRatio="0.5" spyBlackoutDuration="2")" ) );
    sw::optional<sw::RTSSimulation> world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 32, 32 ) );
    sw::Wallet arrWallet[2];
    arrWallet[1].add( world->getSettings()._listResource.front(), 1000 );
    const int32 owner = world->addPlayer( 0, arrWallet[0], sw::float3{} );
    const int32 enemy = world->addPlayer( 1, arrWallet[1], sw::float3{} );
    const auto  spawn = [&world]( const utf8* pID, int32 player, float32 x, float32 z )
    { return world->spawnUnit( sw::hashed_string( pID ), player, sw::float3{ x, 0.0f, z } ); };
    const sw::RTSUnitID hall  = spawn( "hall", enemy, 10.5f, 10.5f );
    const sw::RTSUnitID other = spawn( "hall", enemy, 20.5f, 10.5f );
    const sw::RTSUnitID plant = spawn( "plant", enemy, 10.5f, 20.5f );
    SW_REQUIRE_TRUE( world->train( other, sw::hashed_string( "trooper" ) ) == sw::RTSCommandResult::Ok );
    const sw::RTSUnitID engineer = spawn( "engineer", owner, 20.5f, 13.5f );
    const sw::RTSUnitID thief    = spawn( "spy", owner, 10.5f, 13.5f );
    const sw::RTSUnitID plantSpy = spawn( "spy", owner, 10.5f, 23.5f );
    (void)sw::RTSSimulationTestAccess::issueSmart( *world, engineer, sw::float3{ 21.5f, 0.0f, 11.5f }, other, false );
    (void)sw::RTSSimulationTestAccess::issueSmart( *world, thief, sw::float3{ 11.5f, 0.0f, 11.5f }, hall, false );
    (void)sw::RTSSimulationTestAccess::issueSmart( *world, plantSpy, sw::float3{ 11.5f, 0.0f, 21.5f }, plant, false );
    const int64 before = arrWallet[1].getBalance( world->getSettings()._listResource.front() );
    sw::test::RTSTestWorld::runTicks( *world, 45 );
    SW_EXPECT_EQUAL( world->findUnit( other )->_owner, owner );
    SW_EXPECT_TRUE( world->findUnit( other )->_listProduction.empty() );
    SW_EXPECT_TRUE( world->findUnit( engineer ) == nullptr );
    SW_EXPECT_EQUAL( arrWallet[0].getBalance( world->getSettings()._listResource.front() ), before / 2 );
    SW_EXPECT_TRUE( world->findPlayer( enemy )->isLowPower() );
    sw::test::RTSTestWorld::runTicks( *world, 90 );
    SW_EXPECT_TRUE( world->findPlayer( enemy )->isLowPower() == false );
}

/**
 * @brief [RTSSimulationTest] 결함: 정제소를 빼앗긴 뒤에도 앞 주인의 일꾼이 거기서 계속 캐 가스를 벌었다. 이제 명령을 끝내고 대기열에 둔 채취도 하지 않는다
 */
SW_TEST_CASE( RTSSimulationTest, CapturedExtractorStopsFeedingThePreviousOwner )
{
    constexpr const utf8* kGasXML = R"(
  <Unit id="hall" name="hall" type="Building" hp="1000" footprint="2" depot="true" provides="20" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="geyser" name="geyser" type="Resource" resource="Gas" amount="2500" footprint="2" needsExtractor="true"/>
  <Unit id="refinery" name="refinery" type="Building" extractor="true" hp="500" footprint="2" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="engineer" name="engineer" infantry="true" capturer="true" hp="40" speed="3" producedBy="hall"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" worker="true" hp="60" speed="4" gatherTime="0.5" cargo="8"><Cost resource="Minerals" amount="50"/></Unit>)";
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kGasXML ) );
    sw::optional<sw::RTSSimulation> world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 32, 32 ) );
    sw::Wallet  arrWallet[2];
    const int32 raider = world->addPlayer( 0, arrWallet[0], sw::float3{} );
    const int32 owner  = world->addPlayer( 1, arrWallet[1], sw::float3{} );
    const auto  spawn  = [&world]( const utf8* pID, int32 player, float32 x, float32 z )
    { return world->spawnUnit( sw::hashed_string( pID ), player, sw::float3{ x, 0.0f, z } ); };
    const sw::hashed_string gas{ "Gas" };
    SW_REQUIRE_TRUE( spawn( "hall", owner, 10.5f, 10.5f ).isValid() );
    SW_REQUIRE_TRUE( spawn( "geyser", sw::RTSSimulation::kNoOwner, 15.5f, 10.5f ).isValid() );
    const sw::RTSUnitID extractor = spawn( "refinery", owner, 15.5f, 10.5f );
    const sw::RTSUnitID worker   = spawn( "worker", owner, 13.5f, 10.5f );
    SW_REQUIRE_TRUE( extractor.isValid() );
    SW_REQUIRE_TRUE( world->issueGather( worker, extractor ) == sw::RTSCommandResult::Ok );
    SW_REQUIRE_TRUE( world->issueGather( worker, extractor, true ) == sw::RTSCommandResult::Ok );
    sw::test::RTSTestWorld::runTicks( *world, 180 );
    SW_REQUIRE_TRUE( arrWallet[1].getBalance( gas ) > 0 );

    const sw::RTSUnitID engineer = spawn( "engineer", raider, 15.5f, 13.5f );
    SW_REQUIRE_TRUE( sw::RTSSimulationTestAccess::issueEnter( *world, engineer, extractor ) == sw::RTSCommandResult::Ok );
    sw::test::RTSTestWorld::runTicks( *world, 60 );
    SW_REQUIRE_TRUE( world->findUnit( extractor )->_owner == raider );
    sw::test::RTSTestWorld::runTicks( *world, 120 ); // 빼앗기기 전에 실은 짐은 내려놓는다
    const int64 balance = arrWallet[1].getBalance( gas );
    sw::test::RTSTestWorld::runTicks( *world, 240 );
    SW_EXPECT_EQUAL( balance, arrWallet[1].getBalance( gas ) );
    SW_EXPECT_TRUE( world->findUnit( worker )->isIdle() );
    SW_EXPECT_FALSE( world->findUnit( extractor )->_harvester.isValid() );
}

/** @brief [RTSSimulationTest] 자동 표적 찾기 간격을 적으면 유닛마다 제 차례의 걸음에만 둘레를 찾는다. 적지 않으면 걸음마다 찾는다 */
SW_TEST_CASE( RTSSimulationTest, AutoTargetIntervalSpreadsTheSearch )
{
    constexpr const utf8* kGuardXML = R"(
  <Unit id="guard" name="guard" hp="100" speed="2" damage="5" range="4" producedBy="guard"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="dummy" name="dummy" hp="400" speed="1" producedBy="guard"><Cost resource="Minerals" amount="50"/></Unit>)";
    for ( const bool bInterval : { true, false } )
    {
        sw::RTSCatalog catalog;
        SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kGuardXML, "Minerals", bInterval ? R"(autoTargetInterval="0.5")" : "" ) );
        sw::optional<sw::RTSSimulation> world;
        SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 16, 16 ) );
        sw::Wallet          arrWallet[2];
        const int32         owner = world->addPlayer( 0, arrWallet[0], sw::float3{} );
        const int32         enemy = world->addPlayer( 1, arrWallet[1], sw::float3{} );
        const sw::RTSUnitID guard = world->spawnUnit( sw::hashed_string( "guard" ), owner, sw::float3{ 4.5f, 0.0f, 4.5f } );
        SW_REQUIRE_TRUE( world->spawnUnit( sw::hashed_string( "dummy" ), enemy, sw::float3{ 7.5f, 0.0f, 4.5f } ).isValid() );
        SW_REQUIRE_EQUAL( uint32( 0 ), guard.index() );
        const int32 expectedStep = bInterval ? 10 : 1; // 걸음 0.05 초, 슬롯 0 은 걸음 수가 10 의 배수일 때 찾는다
        for ( int32 step = 1; step <= expectedStep; ++step )
        {
            SW_EXPECT_FALSE( world->findUnit( guard )->_attackTarget.isValid() );
            world->stepOnce();
        }
        SW_EXPECT_TRUE( world->findUnit( guard )->_attackTarget.isValid() );
    }
}

/** @brief [RTSSimulationTest] 자동 배치가 고른 자리는 건물 하나를 놓는 판정도 통과하고, 유닛이 서 있거나 문이 열린 칸을 피한다 */
SW_TEST_CASE( RTSSimulationTest, BuildSiteAvoidsUnitsAndOpenGates )
{
    constexpr const utf8* kSiteXML = R"(
  <Unit id="depot" name="depot" type="Building" hp="500" footprint="2" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="gate" name="gate" type="Building" wall="true" gate="true" hp="600" footprint="2" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" worker="true" hp="60" speed="2"><Cost resource="Minerals" amount="50"/></Unit>)";
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kSiteXML ) );
    sw::optional<sw::RTSSimulation> world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 24, 24 ) );
    sw::Wallet              wallet;
    const int32             owner = world->addPlayer( 0, wallet, sw::float3{} );
    const sw::hashed_string depot{ "depot" };
    const sw::RTSUnitID     gate = world->spawnUnit( sw::hashed_string( "gate" ), owner, sw::float3{ 12.5f, 0.0f, 12.5f } );
    SW_REQUIRE_TRUE( sw::RTSSimulationTestAccess::toggleGate( *world, gate ) == sw::RTSCommandResult::Ok );
    for ( int32 x = 6; x < 20; x += 2 )
    {
        SW_REQUIRE_TRUE( world->spawnUnit( sw::hashed_string( "worker" ), owner, sw::float3{ static_cast<float32>( x ) + 0.5f, 0.0f, 10.5f } ).isValid() );
    }
    sw::int2 found{};
    SW_REQUIRE_TRUE( world->tryGetBuildSite( depot, sw::float3{ 12.5f, 0.0f, 12.5f }, 0, 8, found ) );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::canPlaceBuilding( *world, depot, found ) );
    SW_EXPECT_FALSE( sw::RTSSimulationTestAccess::canPlaceBuilding( *world, depot, sw::int2{ 12, 12 } ) );
    SW_EXPECT_FALSE( sw::RTSSimulationTestAccess::canPlaceBuilding( *world, depot, sw::int2{ 6, 10 } ) );
}

/** @brief [RTSSimulationTest] 해상 유닛은 물에서만 다니고, 조선소는 물에 닿은 곳에만 지으며, 수송선은 뭍이 닿는 곳에서만 내려놓는다. */
SW_TEST_CASE( RTSSimulationTest, NavalUnitsSailOnWater )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits(
        catalog,
        R"(<Unit id="shipyard" name="shipyard" type="Building" hp="500" footprint="3"><Cost resource="Minerals" amount="50"/></Unit><Unit id="gunboat" name="gunboat" naval="true" hp="100" speed="2.5" radius="0.4" producedBy="shipyard" sight="6"><Cost resource="Minerals" amount="50"/></Unit>)"
        R"(<Unit id="transport_ship" name="transport_ship" naval="true" garrison="4" hp="100" speed="2.5" radius="0.6" producedBy="shipyard" sight="6"><Cost resource="Minerals" amount="50"/></Unit><Unit id="marine" name="marine" infantry="true" hp="40" speed="2.25" radius="0.35" sight="6"><Cost resource="Minerals" amount="50"/></Unit>)" ) );
    constexpr int32                   kSize = 32;
    sw::optional<sw::RTSSimulation>   world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, kSize, kSize ) );
    for ( int32 y = 0; y < kSize; ++y )
    {
        for ( int32 x = 8; x < 24; ++x )
        {
            world->setWater( x, y );
        }
    }
    sw::Wallet  wallet;
    const int32 owner = world->addPlayer( 0, wallet, sw::float3{} );

    SW_EXPECT_FALSE( sw::RTSSimulationTestAccess::canPlaceBuilding( *world, sw::hashed_string( "shipyard" ), sw::int2{ 1, 20 } ) );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::canPlaceBuilding( *world, sw::hashed_string( "shipyard" ), sw::int2{ 5, 4 } ) );

    const sw::RTSUnitID boat = world->spawnUnit( sw::hashed_string( "gunboat" ), owner, sw::float3{ 6.5f, 0.0f, 20.5f } );
    SW_REQUIRE_TRUE( boat.isValid() );
    SW_EXPECT_TRUE( world->findUnit( boat )->_position._x >= 8.0f ); // 뭍에 놓으면 가까운 물로 옮긴다
    (void)sw::RTSSimulationTestAccess::issueMove( *world, boat, sw::float3{ 28.5f, 0.0f, 20.5f }, false );
    sw::test::RTSTestWorld::runTicks( *world, 200, sw::GameSeconds{ 0.05f } );
    SW_EXPECT_TRUE( world->findUnit( boat )->_position._x < 24.0f ); // 뭍의 목표에는 물가까지만 간다

    const sw::RTSUnitID ship   = world->spawnUnit( sw::hashed_string( "transport_ship" ), owner, sw::float3{ 8.5f, 0.0f, 10.5f } );
    const sw::RTSUnitID marine = world->spawnUnit( sw::hashed_string( "marine" ), owner, sw::float3{ 6.5f, 0.0f, 10.5f } );
    SW_REQUIRE_TRUE( sw::RTSSimulationTestAccess::issueEnter( *world, marine, ship, false ) == sw::RTSCommandResult::Ok );
    sw::test::RTSTestWorld::runTicks( *world, 60, sw::GameSeconds{ 0.05f } );
    SW_REQUIRE_TRUE( world->findUnit( marine )->isContained() );
    (void)sw::RTSSimulationTestAccess::issueMove( *world, ship, sw::float3{ 15.5f, 0.0f, 10.5f }, false );
    sw::test::RTSTestWorld::runTicks( *world, 100, sw::GameSeconds{ 0.05f } );
    SW_EXPECT_EQUAL( sw::RTSSimulationTestAccess::unloadAll( *world, ship ), 0 ); // 호수 가운데에서는 못 내린다
    (void)sw::RTSSimulationTestAccess::issueMove( *world, ship, sw::float3{ 23.5f, 0.0f, 10.5f }, false );
    sw::test::RTSTestWorld::runTicks( *world, 100, sw::GameSeconds{ 0.05f } );
    SW_EXPECT_EQUAL( sw::RTSSimulationTestAccess::unloadAll( *world, ship ), 1 );
    SW_EXPECT_TRUE( world->findUnit( marine )->_position._x >= 24.0f );
}

/** @brief [RTSSimulationTest] 자원은 규칙의 목록이다. 값은 여러 자원을 함께 빼고, 교역소는 한 자원을 팔아 다른 자원을 산다. */
SW_TEST_CASE( RTSSimulationTest, ResourceListAndTrade )
{
    sw::RTSCatalog catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits(
        catalog, R"(<Unit id="market" name="market" type="Building" market="true" hp="500" footprint="2"/><Unit id="trooper" name="trooper" hp="40" speed="2" producedBy="market"><Cost resource="Minerals" amount="50"/><Cost resource="Crystal" amount="20"/></Unit>)",
        "Minerals,Gas,Crystal", R"(tradeSellAmount="100" tradeBuyAmount="70")" ) );
    sw::optional<sw::RTSSimulation> world;
    SW_REQUIRE_TRUE( sw::RTSSimulation::tryEmplace( world, catalog, 24, 24 ) );
    sw::Wallet              wallet;
    const sw::hashed_string minerals{ "Minerals" };
    const sw::hashed_string gas{ "Gas" };
    const sw::hashed_string crystal{ "Crystal" };
    wallet.add( minerals, 250 );
    const int32         owner  = world->addPlayer( 0, wallet, sw::float3{} );
    const sw::RTSUnitID market = world->spawnUnit( sw::hashed_string( "market" ), owner, sw::float3{ 8.5f, 0.0f, 8.5f } );
    SW_REQUIRE_TRUE( market.isValid() );
    SW_EXPECT_TRUE( world->train( market, sw::hashed_string( "trooper" ) ) == sw::RTSCommandResult::NotEnoughResources );

    sw::hashed_string sell;
    sw::hashed_string buy;
    SW_REQUIRE_TRUE( world->tryGetTradeOffer( owner, sell, buy ) );
    SW_EXPECT_TRUE( sell == minerals );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::trade( *world, market, minerals, crystal ) == sw::RTSCommandResult::Ok );
    SW_EXPECT_EQUAL( wallet.getBalance( minerals ), int64( 150 ) );
    SW_EXPECT_EQUAL( wallet.getBalance( crystal ), int64( 70 ) );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::trade( *world, market, gas, crystal ) == sw::RTSCommandResult::NotEnoughResources );
    SW_EXPECT_TRUE( sw::RTSSimulationTestAccess::trade( *world, market, minerals, minerals ) == sw::RTSCommandResult::CannotDo );
    SW_REQUIRE_TRUE( world->train( market, sw::hashed_string( "trooper" ) ) == sw::RTSCommandResult::Ok );
    SW_EXPECT_EQUAL( wallet.getBalance( minerals ), int64( 100 ) );
    SW_EXPECT_EQUAL( wallet.getBalance( crystal ), int64( 50 ) );
}

SW_TEST_FILE_END()

// RTSSelectionTest — RTS 선택: 같은 종류 고르기, 겹친 유닛 · 상한을 넘는 상태 거절, 그리고 명령 입력 컴포넌트의 저장 계약(고른 유닛 · 부대는 이 컴포넌트의 구간이다). 키트 Game_Client_RealTimeStrategy(nogpu).
#include "pch.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSCommandInputComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"

#include "Foundation/Reflection/ReflectTypeName.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestStateSamples.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSTestWorld.h"
#include "Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSUnitIDTestAccess.h"

SW_TEST_FILE_BEGIN( TestRTSSelection )

using namespace sw;

namespace
{
    constexpr const utf8* kUnitXML = R"(
  <Unit id="command_center" name="command_center" type="Building" hp="1500" armor="1" footprint="4" depot="true" provides="10" producedBy="worker" buildTime="75" sight="10"><Cost resource="Minerals" amount="400"/></Unit>
  <Unit id="worker" name="worker" hp="60" speed="2.8" radius="0.35" damage="5" range="0.2" cooldown="1.1" worker="true" producedBy="command_center" supply="1" buildTime="13" gatherTime="2.8" cargo="8" sight="7"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="marine" name="marine" hp="40" speed="2.25" radius="0.35" damage="6" range="4" cooldown="0.86" targets="Ground,Air" producedBy="command_center" supply="1" buildTime="18" sight="7"><Cost resource="Minerals" amount="50"/></Unit>)";

    constexpr int32 kMapSize = 48;

    // RTSCommandInputComponent 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const utf8* kSelectionField = "_selection";

    const RTSSelection& getSelection( const RTSCommandInputComponent& commandInput )
    {
        return test::ReflectedFieldRead::readReference<RTSSelection>( commandInput, kSelectionField );
    }

    /** @brief id 목록 하나를 고르기 상태의 꼴(개수 uint32 + id 들)로 씁니다. */
    void writeIDs( Archive& outArchive, const vector<uint64>& listID )
    {
        outArchive << static_cast<uint32>( listID.size() );
        for ( const uint64 id : listID )
        {
            outArchive << id;
        }
    }

    /** @brief 두 플레이어가 해병 여덟(네 기 두 줄)과 일꾼 하나를 대칭으로 둔 월드입니다. */
    struct SelectionWorld
    {
        Wallet            _arrWallet[2];
        optional<RTSSimulation> _world;
        vector<RTSUnitID> _arrArmy[2];

        bool setUp( const RTSCatalog& catalog )
        {
            if ( RTSSimulation::tryEmplace( _world, catalog, kMapSize, kMapSize ) == false )
                return false;
            for ( int32 player = 0; player < 2; ++player )
            {
                (void)_world->addPlayer( player, _arrWallet[player], float3{} );
                const auto at = [player]( float32 x, float32 z )
                { return player == 0 ? float3{ x, 0.0f, z } : float3{ kMapSize - x, 0.0f, kMapSize - z }; };
                (void)_world->spawnUnit( hashed_string( "worker" ), player, at( 9.5f, 3.5f ) );
                for ( int32 index = 0; index < 8; ++index )
                {
                    const int32 gridRow = index / 4;
                    _arrArmy[player].push_back( _world->spawnUnit( hashed_string( "marine" ), player, at( 6.5f + static_cast<float32>( index % 4 ), 10.5f + static_cast<float32>( gridRow ) ) ) );
                }
            }
            return _arrArmy[0].front().isValid() && _arrArmy[1].front().isValid();
        }
    };

    /** @brief 상태 칸 전수 테스트의 견본입니다. 빈 고르기의 바이트는 목록 길이 0 뿐이라 한 바이트로는 다른 값이 되지 않는다. 유닛 하나를 고른 상태를 읽힌다. */
    void fillRTSSelectionSample( void* pValue )
    {
        Archive written;
        writeIDs( written, vector<uint64>{ RTSUnitIDTestAccess::getPacked( RTSUnitID::make( 3, 1 ) ) } );
        for ( int32 group = 0; group < RTSSelection::kGroupCount; ++group )
        {
            writeIDs( written, vector<uint64>{} );
        }
        Archive reader( written.getData(), written.getSize() );
        const bool bRead = static_cast<RTSSelection*>( pValue )->readState( reader );
        SW_ASSERT( bRead );
    }

    SW_TEST_STATE_SAMPLE( RTSSelection, "RTSSelection", &fillRTSSelectionSample );
} // namespace

/**
 * @brief [RTSSelectionTest] 결함: 선택과 부대가 겹친 유닛과 상한을 넘는 선택을 그대로 받았다. 거절하고 선택을 둔다. 없는 유닛의 id 는 죽은 유닛의 id 와 같아 받는다
 */
SW_TEST_CASE( RTSSelectionTest, SelectionStateRefusesRepeatedAndOverLimit )
{
    const auto writeLists = []( const vector<uint64>& listSelected, const vector<uint64>& listFirstGroup, Archive& outArchive )
    {
        writeIDs( outArchive, listSelected );
        writeIDs( outArchive, listFirstGroup );
        for ( int32 group = 1; group < RTSSelection::kGroupCount; ++group )
        {
            writeIDs( outArchive, vector<uint64>{} );
        }
    };
    const uint64 first  = RTSUnitIDTestAccess::getPacked( RTSUnitID::make( 1, 1 ) );
    const uint64 second = RTSUnitIDTestAccess::getPacked( RTSUnitID::make( 2, 1 ) );
    const uint64 third  = RTSUnitIDTestAccess::getPacked( RTSUnitID::make( 3, 1 ) );

    RTSSelection selection;
    selection.setMaxCount( 2 );

    Archive writtenValid;
    writeLists( { first, second }, { third }, writtenValid );
    Archive readingValid( writtenValid.getData(), writtenValid.getSize() );
    SW_REQUIRE_TRUE( selection.readState( readingValid ) );
    SW_EXPECT_EQUAL( size_t( 2 ), selection.getSelected().size() );

    Archive writtenRepeated;
    writeLists( { third, third }, {}, writtenRepeated );
    Archive readingRepeated( writtenRepeated.getData(), writtenRepeated.getSize() );
    SW_EXPECT_FALSE( selection.readState( readingRepeated ) );

    Archive writtenGroupRepeated;
    writeLists( { third }, { first, first }, writtenGroupRepeated );
    Archive readingGroupRepeated( writtenGroupRepeated.getData(), writtenGroupRepeated.getSize() );
    SW_EXPECT_FALSE( selection.readState( readingGroupRepeated ) );

    Archive writtenOver;
    writeLists( { first, second, third }, {}, writtenOver );
    Archive readingOver( writtenOver.getData(), writtenOver.getSize() );
    SW_EXPECT_FALSE( selection.readState( readingOver ) );

    SW_REQUIRE_EQUAL( size_t( 2 ), selection.getSelected().size() );
    SW_EXPECT_EQUAL( first, RTSUnitIDTestAccess::getPacked( selection.getSelected()[0] ) );
}

/** @brief [RTSSelectionTest] 더블 클릭 선택은 사각형 안의 같은 종류인 내 유닛만 고른다. 남의 유닛을 누르면 그것 하나만 고르고 명령은 줄 수 없다. */
SW_TEST_CASE( RTSSelectionTest, SelectSameTypePicksOwnUnitsOfThatTypeInTheRect )
{
    RTSCatalog catalog;
    SW_REQUIRE_TRUE( test::RTSTestWorld::loadUnits( catalog, kUnitXML ) );
    SelectionWorld match;
    SW_REQUIRE_TRUE( match.setUp( catalog ) );
    RTSSelection selection;
    selection.setPlayer( 0 );
    const float3 mapMin{ 0.0f, 0.0f, 0.0f };
    const float3 mapMax{ static_cast<float32>( kMapSize ), 0.0f, static_cast<float32>( kMapSize ) };

    // 맵 전체: 내 해병 8 — 내 일꾼과 상대 해병은 빠진다
    selection.selectSameType( *match._world, match._arrArmy[0][0], mapMin, mapMax );
    SW_REQUIRE_EQUAL( size_t( 8 ), selection.getSelected().size() );
    SW_EXPECT_EQUAL( RTSUnitIDTestAccess::getPacked( match._arrArmy[0][0] ), RTSUnitIDTestAccess::getPacked( selection.getPrimary() ) ); // 누른 유닛이 맨 앞이다
    for ( const RTSUnitID unitID : selection.getSelected() )
    {
        const RTSUnit* pUnit = match._world->findUnit( unitID );
        SW_REQUIRE_NOT_NULL( pUnit );
        SW_EXPECT_EQUAL( 0, pUnit->_owner );
        SW_EXPECT_TRUE( pUnit->_pDef->_id == hashed_string( "marine" ) );
    }
    SW_EXPECT_TRUE( selection.isCommandable( *match._world ) );

    // 좁은 사각형: 앞줄(z 10.5)의 네 기만 — 모서리 순서는 상관없다
    selection.selectSameType( *match._world, match._arrArmy[0][0], float3{ 10.0f, 0.0f, 10.9f }, float3{ 6.0f, 0.0f, 10.0f } );
    SW_EXPECT_EQUAL( size_t( 4 ), selection.getSelected().size() );

    // 남의 유닛을 누르면 그것 하나만 고른다
    selection.selectSameType( *match._world, match._arrArmy[1][0], mapMin, mapMax );
    SW_REQUIRE_EQUAL( size_t( 1 ), selection.getSelected().size() );
    SW_EXPECT_TRUE( selection.isSelected( match._arrArmy[1][0] ) );
    SW_EXPECT_FALSE( selection.isCommandable( *match._world ) );
}

/** @brief [RTSSelectionTest] 저장 계약: 고른 유닛 · 부대는 명령 입력 컴포넌트의 구간이다 — 쓰고 다른 컴포넌트에 되돌리면 같고, 깨진 바이트는 거절하고 고르기를 둔다 */
SW_TEST_CASE( RTSSelectionTest, CommandInputKeepsTheSelectionInItsOwnState )
{
    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Director" ) );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SkirmishGameModeComponent>() );
    RTSCommandInputComponent* const pCommandInput = pObject->addComponent<RTSCommandInputComponent>();
    SW_REQUIRE_NOT_NULL( pCommandInput );

    const RTSUnitID selected = RTSUnitID::make( 3, 1 );
    const RTSUnitID grouped  = RTSUnitID::make( 5, 2 );
    Archive         written;
    StateIOTestAccess::writeReflectedHeader<RTSCommandInputComponent>( written ); // 칸은 선언 차례(고르기, 고르기가 속한 판)다
    writeIDs( written, vector<uint64>{ RTSUnitIDTestAccess::getPacked( selected ) } );
    writeIDs( written, vector<uint64>{ RTSUnitIDTestAccess::getPacked( grouped ) } );
    for ( int32 group = 1; group < RTSSelection::kGroupCount; ++group )
    {
        writeIDs( written, vector<uint64>{} );
    }
    written << uint64{ 7 }; // 이 고르기가 속한 판
    vector<uint8> bytes;
    written.writeData( bytes );
    sw::ComponentStateCodec::restoreComponent( *pCommandInput, vector<uint8>( bytes ) );
    SW_EXPECT_TRUE( pCommandInput->isSelected( selected ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), getSelection( *pCommandInput ).getGroup( 0 ).size() );
    SW_EXPECT_EQUAL( RTSUnitIDTestAccess::getPacked( grouped ), RTSUnitIDTestAccess::getPacked( getSelection( *pCommandInput ).getGroup( 0 )[0] ) );

    // 쓴 바이트는 되돌린 것과 같다.
    Archive rewritten;
    pCommandInput->writeState( rewritten );
    vector<uint8> rewrittenBytes;
    rewritten.writeData( rewrittenBytes );
    SW_EXPECT_TRUE( rewrittenBytes == bytes );

    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    bytes.pop_back();
    sw::ComponentStateCodec::restoreComponent( *pCommandInput, std::move( bytes ) );
    SW_EXPECT_TRUE( pCommandInput->isSelected( selected ) );
}

SW_TEST_FILE_END()

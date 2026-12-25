#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionProgress.h"

#include "Framework/TestCaseRegistration.h"

#include <cstring>

SW_TEST_FILE_BEGIN( TestInteractionProgress )

using namespace sw;

namespace
{
    constexpr uint32 kSurvivorID = 0xA1B2C3D4u;
    constexpr uint32 kStrangerID = 0x11223344u;

    InteractionRules makeSkillCheckDesc()
    {
        InteractionRules desc;
        desc._duration           = Duration::fromSeconds( 100 );
        desc._skillCheckInterval = Duration::fromMilliseconds( 100 );
        desc._maxParticipants    = 2;
        return desc;
    }
} // namespace

/**
 * @brief [InteractionProgressTest] 붙지 않은 사람에게 걸린 스킬 체크가 든 바이트는 거절한다
 * @details `leave` 는 떠난 사람의 체크를 거두므로 이 상태는 깨진 바이트에서만 온다. 결함이면 읽기가 통과해 남지 않은 사람의 놓침으로 진행량이 깎였다.
 *          변이: `validateRead` 의 체크 대상 검사를 지우면 고친 바이트를 읽는 단언이 진다.
 */
SW_TEST_CASE( InteractionProgressTest, RestoreRefusesASkillCheckForSomeoneNotInteracting )
{
    TimingJudge  judge;
    TimingWindow window;
    window._grade = hashed_string( "Good" );
    judge.setWindows( { window } );

    InteractionProgress progress;
    SW_REQUIRE_TRUE( progress.initialize( makeSkillCheckDesc(), &judge, 7u ) );
    SW_REQUIRE_TRUE( progress.join( kSurvivorID ) );
    for ( int32 step = 0; step < 100 && progress.hasPendingSkillCheck() == false; ++step )
    {
        progress.update( GameSeconds{ 0.05f } );
    }
    SW_REQUIRE_TRUE( progress.hasPendingSkillCheck() );
    SW_REQUIRE_TRUE( progress.getSkillCheckParticipant() == kSurvivorID );

    Archive written;
    progress.writeState( written );
    vector<uint8> listByte( written.getData(), written.getData() + written.getSize() );

    // 참가자 목록과 체크 대상 둘에만 이 id 가 있다. 어느 쪽이 앞이든 하나를 바꾸면 체크 대상이 목록 밖이 된다.
    vector<size_t> listOffset;
    for ( size_t offset = 0; offset + sizeof( uint32 ) <= listByte.size(); ++offset )
    {
        uint32 value = 0;
        std::memcpy( &value, listByte.data() + offset, sizeof( uint32 ) );
        if ( value == kSurvivorID )
            listOffset.push_back( offset );
    }
    SW_REQUIRE_EQUAL( size_t{ 2 }, listOffset.size() );

    InteractionProgress intact;
    SW_REQUIRE_TRUE( intact.initialize( makeSkillCheckDesc(), &judge, 7u ) );
    Archive intactReading( listByte.data(), listByte.size() );
    SW_EXPECT_TRUE( intact.readState( intactReading ) ); // 고치지 않은 바이트는 읽힌다

    std::memcpy( listByte.data() + listOffset[0], &kStrangerID, sizeof( uint32 ) );
    InteractionProgress restored;
    SW_REQUIRE_TRUE( restored.initialize( makeSkillCheckDesc(), &judge, 7u ) );
    Archive patchedReading( listByte.data(), listByte.size() );
    SW_EXPECT_FALSE( restored.readState( patchedReading ) );
    SW_EXPECT_FALSE( restored.hasPendingSkillCheck() ); // 거절하면 상태는 그대로다
}

SW_TEST_FILE_END()

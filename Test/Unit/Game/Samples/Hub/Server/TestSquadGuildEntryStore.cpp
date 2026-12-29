// SquadGuildEntryStoreTest — 길드 협동 보스의 하루 입장이 저장소에 남는다: 서버를 다시 세워도, 다른 서버에 붙어도 쓴 횟수가 다시 차지 않는다(메모리 저장소).
#include "pch.h"

#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Samples/Hub/Server/SquadGuildEntryStore.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSquadGuildEntryStore )

using namespace sw;

namespace
{
    /** @brief 하루 두 번의 입장과, 저장소 앞 하나에 청하고 답을 거두는 길입니다. */
    struct SquadGuildEntryFixture
    {
        static constexpr uint64 kAccount = 42;
        static constexpr int64  kDay     = 100;

        MemoryServiceDatabase            _database{};
        PeriodicProgressRules            _rules{};
        hashed_string                    _allowanceID{ "GuildBoss" };
        shared_ptr<SquadGuildEntryInbox> _pInbox{ make_shared<SquadGuildEntryInbox>() };

        SquadGuildEntryFixture()
        {
            AllowanceDef entry;
            entry._id    = _allowanceID;
            entry._limit = 2;
            _rules._listAllowance.push_back( entry );
        }

        SquadGuildEntryResult takeOne( MemoryServiceStore& store )
        {
            (void)store.pollCompletions();
            const vector<SquadGuildEntryResult> listResult = _pInbox->take();
            SW_EXPECT_EQUAL( size_t{ 1 }, listResult.size() );
            return listResult.empty() ? SquadGuildEntryResult{} : listResult.front();
        }

        SquadGuildEntryResult spend( MemoryServiceStore& store, int64 day )
        {
            SquadGuildEntryStore::submitSpend( store, _pInbox, kAccount, _rules, _allowanceID, day );
            return takeOne( store );
        }
    };
} // namespace

/** @brief [SquadGuildEntryStoreTest] 상한까지만 내주고, 저장소 앞을 새로 세워도(서버 재시작 · 다른 서버) 다시 차지 않으며 다음 날 찬다 */
SW_TEST_CASE( SquadGuildEntryStoreTest, SpentEntriesSurviveAServerRestart )
{
    SquadGuildEntryFixture fixture;
    {
        MemoryServiceStore store( &fixture._database );
        SW_EXPECT_TRUE( fixture.spend( store, SquadGuildEntryFixture::kDay )._bGranted == SW_TRUE );
        SW_EXPECT_TRUE( fixture.spend( store, SquadGuildEntryFixture::kDay )._bGranted == SW_TRUE );
        const SquadGuildEntryResult refused = fixture.spend( store, SquadGuildEntryFixture::kDay );
        SW_EXPECT_TRUE( refused._bOk == SW_TRUE );
        SW_EXPECT_TRUE( refused._bGranted == SW_FALSE );
    }

    MemoryServiceStore restarted( &fixture._database );
    SquadGuildEntryStore::submitLoad( restarted, fixture._pInbox, SquadGuildEntryFixture::kAccount );
    const SquadGuildEntryResult loaded = fixture.takeOne( restarted );
    SW_REQUIRE_TRUE( loaded._bOk == SW_TRUE );
    SW_EXPECT_TRUE( loaded._bSpend == SW_FALSE );
    SW_EXPECT_EQUAL( 0, loaded._progress.getRemaining( fixture._rules, fixture._allowanceID ) );
    SW_EXPECT_TRUE( fixture.spend( restarted, SquadGuildEntryFixture::kDay )._bGranted == SW_FALSE );

    const SquadGuildEntryResult nextDay = fixture.spend( restarted, SquadGuildEntryFixture::kDay + 1 );
    SW_EXPECT_TRUE( nextDay._bGranted == SW_TRUE );
    SW_EXPECT_EQUAL( 1, nextDay._progress.getRemaining( fixture._rules, fixture._allowanceID ) );
}

SW_TEST_FILE_END()

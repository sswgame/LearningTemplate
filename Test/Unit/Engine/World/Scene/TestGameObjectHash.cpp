// GameObjectHash — 오브젝트별 해시 목록과 리플레이 요약을 견줘 다른 오브젝트를 이름으로 짚는다. 목록의 글은 TestGameObjectHashReport 가 본다.
#include "pch.h"

#include "Engine/World/Scene/GameObjectHash.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGameObjectHash )

using namespace sw;

/**
 * @brief [GameObjectHashTest] 오브젝트별 해시 목록 둘을 견주면 다른 오브젝트의 이름만 짚는다
 * @details 어긋난 틱에서 두 프로세스의 `state.objects` 답을 견줘 어느 오브젝트가 다른지 찾는 길이다(어긋난 오브젝트 짚기).
 */
SW_TEST_CASE( GameObjectHashTest, DifferingObjectsAreNamed )
{
    const vector<GameObjectHash> listLeft = {
        GameObjectHash{       "Door", 0x1111ull},
        GameObjectHash{       "Hero", 0x2222ull},
        GameObjectHash{"Spawn Point", 0x3333ull}
    };
    vector<string> listName;
    SW_EXPECT_FALSE( GameObjectHash::tryGetDifferingObjects( listLeft, listLeft, listName ) );
    SW_EXPECT_TRUE( listName.empty() );

    // Hero 의 해시가 다르고, Door 는 한쪽에만 있다.
    vector<GameObjectHash> listRight = listLeft;
    listRight[1]._hash               = 0x9999ull;
    listRight.erase( listRight.begin() );
    SW_EXPECT_TRUE( GameObjectHash::tryGetDifferingObjects( listLeft, listRight, listName ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listName.size() );
    SW_EXPECT_TRUE( listName[0] == "Door" );
    SW_EXPECT_TRUE( listName[1] == "Hero" );
}

/**
 * @brief [GameObjectHashTest] 리플레이 요약(`appendDigest`)과 재생 쪽 목록을 견주면 해시가 다른 오브젝트 · 재생에만 있는 오브젝트는 이름으로,
 *        기록에만 있는 오브젝트는 `#<이름 해시>` 로 짚고, 항목 크기의 배수가 아닌 요약은 거절한다
 */
SW_TEST_CASE( GameObjectHashTest, ADigestNamesTheObjectsThatDiffer )
{
    const vector<GameObjectHash> listRecorded = {
        GameObjectHash{  "Door", 0x1111ull},
        GameObjectHash{  "Hero", 0x2222ull},
        GameObjectHash{"Sentry", 0x3333ull}
    };
    vector<uint8> digest;
    GameObjectHash::appendDigest( listRecorded, digest );
    SW_REQUIRE_EQUAL( listRecorded.size() * GameObjectHash::kDigestEntryBytes, digest.size() );

    vector<string> listName;
    SW_EXPECT_TRUE( GameObjectHash::tryGetDifferingFromDigest( digest, listRecorded, listName ) );
    SW_EXPECT_TRUE( listName.empty() );

    // Hero 의 해시가 다르고, Door 는 기록에만, Turret 은 재생에만 있다.
    vector<GameObjectHash> listReplayed = listRecorded;
    listReplayed[1]._hash               = 0x9999ull;
    listReplayed.erase( listReplayed.begin() );
    listReplayed.push_back( GameObjectHash{ "Turret", 0x4444ull } );
    SW_EXPECT_TRUE( GameObjectHash::tryGetDifferingFromDigest( digest, listReplayed, listName ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), listName.size() );
    SW_EXPECT_TRUE( listName[0].size() == 9 && listName[0][0] == '#' ); // 기록에만 있는 Door 는 이름을 모른다
    SW_EXPECT_TRUE( listName[1] == "Hero" );
    SW_EXPECT_TRUE( listName[2] == "Turret" );

    digest.pop_back();
    SW_EXPECT_FALSE( GameObjectHash::tryGetDifferingFromDigest( digest, listRecorded, listName ) );
    SW_EXPECT_TRUE( listName.empty() );
}

SW_TEST_FILE_END()

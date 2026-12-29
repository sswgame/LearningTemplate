// AssetReadTrace — 읽기 기록과 지문: 읽은 파일이 그대로면 지문이 그대로이고, 내용 · 있음 · 나열이 바뀌면 낡는다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetReadTrace.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Compose/ScopedAssetTags.h"

SW_TEST_FILE_BEGIN( TestAssetReadTrace )

using namespace sw;

namespace
{
    struct AssetReadTraceTestUtil
    {
        /** @brief 도메인의 @p pName 을 글로 읽는 동안의 지문입니다. 읽기가 지면 케이스 실패입니다. */
        static AssetReadDigest readText( const utf8* pName )
        {
            AssetReadTrace trace;
            string         text;
            SW_EXPECT_TRUE( AssetIO::readTextAsset( test::ScopedScratchDomain::makeID( pName ), text ) );
            return trace.makeDigest();
        }
    };
    using Util = AssetReadTraceTestUtil;
} // namespace

/**
 * @brief [AssetReadTraceTest] 읽은 파일이 그대로면 지문이 그대로이고(다시 읽을 까닭이 없다), 내용이 바뀌면 낡는다. 같은 내용을 다시 쓴 것은 바뀐 것이 아니다
 * @details 게임 인스턴스가 다시 설 때 입력 맵 · 오디오 이벤트 · 카탈로그가 "읽어 둔 것을 그대로 써도 되는가" 를 이 판정으로 묻는다. 판정은 쓰기 시각이 아니라 내용이다.
 */
SW_TEST_CASE( AssetReadTraceTest, DigestIsCurrentUntilTheContentChanges )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              filePath = domain.makeDiskPath( "data.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( filePath, "<A/>" ).has_value() );

    const AssetReadDigest digest = Util::readText( "data.xml" );
    SW_EXPECT_FALSE( digest.empty() );
    SW_EXPECT_TRUE( digest.isCurrent() );
    SW_EXPECT_TRUE( digest.isCurrent() ); // 대조는 기록을 바꾸지 않는다

    SW_REQUIRE_TRUE( FileUtil::writeFile( filePath, "<A/>" ).has_value() );
    SW_EXPECT_TRUE( digest.isCurrent() ); // 같은 내용

    SW_REQUIRE_TRUE( FileUtil::writeFile( filePath, "<B/>" ).has_value() ); // 같은 크기 · 같은 틱이어도 내용이 다르다
    SW_EXPECT_FALSE( digest.isCurrent() );

    SW_REQUIRE_TRUE( FileUtil::removeFile( filePath ).has_value() );
    SW_EXPECT_FALSE( digest.isCurrent() ); // 사라진 것도 바뀐 것이다
}

/**
 * @brief [AssetReadTraceTest] 없어서 읽지 못한 것과 있는지만 본 것도 입력이다 — 없던 파일(덮어쓰기 층 · 있을 때만 읽는 표)이 생기거나 있던 파일이 사라지면 낡는다
 */
SW_TEST_CASE( AssetReadTraceTest, MissingAndPresentAssetsAreInputs )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              presentPath = domain.makeDiskPath( "present.xml" );
    const AbsolutePath              layerPath   = domain.makeDiskPath( "layer.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( presentPath, "<A/>" ).has_value() );

    AssetReadDigest missingDigest;
    AssetReadDigest presentDigest;
    {
        AssetReadTrace trace;
        string         text;
        SW_EXPECT_FALSE( AssetIO::hasAsset( test::ScopedScratchDomain::makeID( "layer.xml" ) ) );
        SW_EXPECT_FALSE( AssetIO::readTextAsset( test::ScopedScratchDomain::makeID( "layer.xml" ), text ) );
        missingDigest = trace.makeDigest();
    }
    {
        AssetReadTrace trace;
        SW_EXPECT_TRUE( AssetIO::hasAsset( test::ScopedScratchDomain::makeID( "present.xml" ) ) );
        presentDigest = trace.makeDigest();
    }
    SW_EXPECT_TRUE( missingDigest.isCurrent() );
    SW_EXPECT_TRUE( presentDigest.isCurrent() );

    SW_REQUIRE_TRUE( FileUtil::writeFile( layerPath, "<A/>" ).has_value() );
    SW_EXPECT_FALSE( missingDigest.isCurrent() );

    SW_REQUIRE_TRUE( FileUtil::writeFile( presentPath, "<B/>" ).has_value() );
    SW_EXPECT_TRUE( presentDigest.isCurrent() ); // 있는지만 본 읽기는 내용에 기대지 않았다
    SW_REQUIRE_TRUE( FileUtil::removeFile( presentPath ).has_value() );
    SW_EXPECT_FALSE( presentDigest.isCurrent() );
}

/**
 * @brief [AssetReadTraceTest] 폴더 나열도 입력이다 — 파일이 하나 생기면 그 목록에 기댄 결과(외형 프리셋 폴더)는 낡는다
 */
SW_TEST_CASE( AssetReadTraceTest, FolderListingIsAnInput )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              folder = domain.makeDiskFolder( "presets" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "a.preset.xml" ), "<A/>" ).has_value() );

    AssetReadDigest digest;
    {
        AssetReadTrace  trace;
        vector<AssetID> listID;
        SW_EXPECT_TRUE( AssetIO::collectAssets( test::ScopedScratchDomain::makeID( "presets" ), ".preset.xml", listID ) == ReadResult::Read );
        SW_EXPECT_EQUAL( size_t{ 1 }, listID.size() );
        digest = trace.makeDigest();
    }
    SW_EXPECT_TRUE( digest.isCurrent() );

    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "other.txt" ), "x" ).has_value() );
    SW_EXPECT_TRUE( digest.isCurrent() ); // 거르개 밖의 파일은 목록을 바꾸지 않는다

    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "b.preset.xml" ), "<B/>" ).has_value() );
    SW_EXPECT_FALSE( digest.isCurrent() );
}

/**
 * @brief [AssetReadTraceTest] 대조할 근거가 없는 지문은 늘 낡은 것으로 답한다 — 기본값, 아무것도 읽지 않은 기록, 되짚을 수 없는 읽기(디스크 경로)가 섞인 기록
 * @details "그대로다" 는 다시 읽지 않아도 된다는 약속이라, 모르는 경우는 모두 "다시 읽어라" 쪽으로 접는다.
 */
SW_TEST_CASE( AssetReadTraceTest, DigestWithoutEvidenceIsNeverCurrent )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              filePath = domain.makeDiskPath( "data.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( filePath, "<A/>" ).has_value() );

    const AssetReadDigest emptyDigest;
    SW_EXPECT_TRUE( emptyDigest.empty() );
    SW_EXPECT_FALSE( emptyDigest.isCurrent() );

    AssetReadDigest nothingRead;
    {
        AssetReadTrace trace;
        nothingRead = trace.makeDigest();
    }
    SW_EXPECT_TRUE( nothingRead.empty() );
    SW_EXPECT_FALSE( nothingRead.isCurrent() );

    AssetReadDigest diskRead;
    {
        AssetReadTrace trace;
        string         text;
        SW_EXPECT_TRUE( AssetIO::readTextAsset( test::ScopedScratchDomain::makeID( "data.xml" ), text ) );
        SW_EXPECT_TRUE( AssetIO::readTextFile( filePath, text ) ); // 디스크 경로는 에셋 id 로 되짚지 않는다
        diskRead = trace.makeDigest();
    }
    SW_EXPECT_FALSE( diskRead.empty() );
    SW_EXPECT_FALSE( diskRead.isCurrent() );
}

/**
 * @brief [AssetReadTraceTest] 안쪽 기록의 읽기는 바깥 기록에도 적히고, 읽지 않고 내준 결과의 지문은 `replay` 로 바깥에 다시 적힌다
 * @details 든 결과를 그대로 내준 쪽이 다시 적지 않으면 바깥 결과가 그 파일을 몰라, 파일이 바뀌어도 바깥이 낡지 않는다.
 */
SW_TEST_CASE( AssetReadTraceTest, InnerReadsAndReplayedDigestsReachTheOuterTrace )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              innerPath = domain.makeDiskPath( "inner.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( innerPath, "<A/>" ).has_value() );

    AssetReadDigest innerDigest;
    AssetReadDigest outerDigest;
    {
        AssetReadTrace outer;
        SW_EXPECT_TRUE( AssetReadTrace::isRecording() );
        innerDigest = Util::readText( "inner.xml" );
        outerDigest = outer.makeDigest();
    }
    SW_EXPECT_FALSE( AssetReadTrace::isRecording() );

    AssetReadDigest replayedDigest;
    {
        AssetReadTrace outer;
        AssetReadTrace::replay( innerDigest ); // 읽어 둔 것을 그대로 내주는 쪽이 하는 일
        replayedDigest = outer.makeDigest();
    }
    SW_EXPECT_TRUE( outerDigest.isCurrent() );
    SW_EXPECT_TRUE( replayedDigest.isCurrent() );

    SW_REQUIRE_TRUE( FileUtil::writeFile( innerPath, "<B/>" ).has_value() );
    SW_EXPECT_FALSE( innerDigest.isCurrent() );
    SW_EXPECT_FALSE( outerDigest.isCurrent() );
    SW_EXPECT_FALSE( replayedDigest.isCurrent() );
}

/**
 * @brief [AssetReadTraceTest] 태그가 바뀌면 읽는 동안 그 태그를 물은 지문만 낡는다 — 태그를 묻지 않은 지문 · 다른 태그만 물은 지문은 파일 대조로 족하고, 다시 적은(`replay`) 바깥 지문도 함께 낡는다
 * @details 태그를 물은 읽기는 조건(`_when`)을 푼 결과라 파일이 그대로여도 달라진다. 묻지 않은 읽기까지 낡히면 언어를 고른 직후의 표 · 카탈로그가 낡아
 *          게임이 다시 설 때 한 번 더 읽힌다. 음성 대조: 뜬 것만으로 낡히거나 어느 태그든 낡히면 `otherTagDigest` 단언이, 아예 대조하지 않으면 `taggedDigest` 단언이 진다.
 */
SW_TEST_CASE( AssetReadTraceTest, TagChangeStalesOnlyDigestsThatReadTheTags )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "data.xml" ), "<A/>" ).has_value() );
    AssetTags& tags = engine::EngineScopeUtil::getSubsystem<AssetTags>();

    const AssetReadDigest rawDigest        = Util::readText( "data.xml" );
    const auto            readWithTagQuery = [&tags]( string_view tag )
    {
        AssetReadTrace trace;
        string         text;
        SW_EXPECT_TRUE( AssetIO::readTextAsset( test::ScopedScratchDomain::makeID( "data.xml" ), text ) );
        (void)tags.capture().contains( tag ); // 조건을 푸는 읽기(`AssetComposer::compose`)가 태그를 묻는 길이다
        return trace.makeDigest();
    };
    const AssetReadDigest taggedDigest   = readWithTagQuery( "locale.readtrace" );
    const AssetReadDigest otherTagDigest = readWithTagQuery( "quality.readtrace" );
    AssetReadDigest       replayedDigest;
    {
        AssetReadTrace outer;
        AssetReadTrace::replay( taggedDigest );
        replayedDigest = outer.makeDigest();
    }
    SW_EXPECT_TRUE( rawDigest.isCurrent() );
    SW_EXPECT_TRUE( taggedDigest.isCurrent() );
    SW_EXPECT_TRUE( replayedDigest.isCurrent() );

    AssetTagSet changed = tags.capture();
    changed.removeAxis( AssetTags::kLocaleAxis );
    changed.add( AssetTags::kLocaleAxis, "readtrace" );
    const test::ScopedAssetTags scopedTags{ changed }; // 끝에서 태그를 되돌린다
    SW_EXPECT_TRUE( rawDigest.isCurrent() );
    SW_EXPECT_TRUE( otherTagDigest.isCurrent() );
    SW_EXPECT_FALSE( taggedDigest.isCurrent() );
    SW_EXPECT_FALSE( replayedDigest.isCurrent() );
}

SW_TEST_FILE_END()

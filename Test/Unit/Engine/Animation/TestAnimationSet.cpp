// AnimationSet — 이름 → 클립 표: 바탕 셋 위 차이, 다른 셋의 클립 빌리기, 잘못된 줄 거절, 왕복.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/AnimationSet.h"
#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/TestPlayable.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestAnimationSet )

using namespace sw;

namespace
{
    struct AnimationSetTestUtil
    {
        /** @brief 표에서 이름의 경로를 읽습니다. 없으면 빈 글입니다. */
        static string findPath( const AnimationSet& animationSet, const utf8* pName )
        {
            const string* const pPath = animationSet.findClipPath( hashed_string( pName ) );
            return pPath != nullptr ? *pPath : string{};
        }

        /** @brief 공유 파일 두 줄(idle · walk)인 셋 파일을 씁니다. 에셋 경로를 돌려줍니다. */
        static string writeBaseSet( const test::ScopedScratchDomain& domain, const utf8* pFileName )
        {
            AnimationSet animationSet;
            animationSet.setClip( "Idle", "common/animation/aaaa.animclip" );
            animationSet.setClip( "walk", "common/animation/bbbb.animclip" );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFileName ), animationSet.saveToString() ).has_value() );
            return test::ScopedScratchDomain::makeID( pFileName ).str();
        }

        /** @brief 두 본의 1 초 클립 파일을 씁니다. 에셋 경로를 돌려줍니다. */
        static string writeClip( const test::ScopedScratchDomain& domain, const utf8* pFileName )
        {
            const IAnimationCodec* const pCodec = IAnimationCodec::getEntries().findByName( "raw" );
            AnimationClip                clip;
            const bool                   bWritten = pCodec != nullptr &&
                                  clip.compressFrom( test::PlayableTestUtil::makeChainRawClip( test::PlayableTestUtil::makeChainSkeleton( 2u ), 31u, 30.0f, 0.5f ), *pCodec, AnimationCodecSettings{}, nullptr ) &&
                                  clip.saveToFile( domain.makeDiskPath( pFileName ) );
            SW_EXPECT_TRUE( bWritten );
            return test::ScopedScratchDomain::makeID( pFileName ).str();
        }
    };
} // namespace

/**
 * @brief [AnimationSetTest] 표는 저장 뒤 읽어도 같고 이름은 대소문자를 가리지 않는다(애니메이터는 상태 이름을 그대로 넘긴다)
 */
SW_TEST_CASE( AnimationSetTest, RoundTripsAndIgnoresNameCase )
{
    AnimationSet written;
    written.setClip( "Walk", "common/animation/bbbb.animclip" );
    written.setClip( "idle", "common/animation/aaaa.animclip" );
    const string text = written.saveToString();

    AnimationSet read;
    SW_REQUIRE_TRUE( read.loadFromDetachedText( text, "<test>" ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, read.getEntries().size() );
    SW_EXPECT_EQUAL( string( "idle" ), read.getEntries().begin()->_name ); // 이름순
    SW_EXPECT_EQUAL( string( "common/animation/bbbb.animclip" ), AnimationSetTestUtil::findPath( read, "WALK" ) );
    SW_EXPECT_TRUE( read.findClipPath( hashed_string( "run" ) ) == nullptr );
    SW_EXPECT_EQUAL( text, read.saveToString() ); // 같은 표는 같은 바이트(스탬프의 결과 해시)
}

/**
 * @brief [AnimationSetTest] 바탕 셋 위에 차이만 적는다 — 같은 이름은 덮고, 다른 셋의 클립은 셋과 이름으로 빌린다(손으로 쓰는 셋은 내용 키 경로를 적지 않는다)
 */
SW_TEST_CASE( AnimationSetTest, BaseAndBorrowedClipsFlattenIntoOneTable )
{
    const test::ScopedScratchDomain domain;
    const string                    base = AnimationSetTestUtil::writeBaseSet( domain, "base.animset.xml" );
    AnimationSet                    other;
    other.setClip( "farm_harvest", "common/animation/cccc.animclip" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "other.animset.xml" ), other.saveToString() ).has_value() );
    const string otherID = test::ScopedScratchDomain::makeID( "other.animset.xml" ).str();

    StringBuilder<constant::buffer::kMax512> text;
    text.appendFormat( "<AnimationSet formatVersion=\"0\" _base=\"%#\">"                              //
                       "<clip name=\"walk\" path=\"common/animation/dddd.animclip\" />"            // 차이
                       "<clip name=\"farm_harvest\" set=\"%#\" />"                                    // 같은 이름을 빌린다
                       "<clip name=\"harvest\" set=\"%#\" source=\"farm_harvest\" /></AnimationSet>", // 다른 이름으로 빌린다
                       base, otherID, otherID );
    AnimationSet animationSet;
    SW_REQUIRE_TRUE( animationSet.loadFromDetachedText( text.view(), "<test>" ) );
    SW_EXPECT_EQUAL( string( "common/animation/aaaa.animclip" ), AnimationSetTestUtil::findPath( animationSet, "idle" ) ); // 바탕 그대로
    SW_EXPECT_EQUAL( string( "common/animation/dddd.animclip" ), AnimationSetTestUtil::findPath( animationSet, "walk" ) );
    SW_EXPECT_EQUAL( string( "common/animation/cccc.animclip" ), AnimationSetTestUtil::findPath( animationSet, "farm_harvest" ) );
    SW_EXPECT_EQUAL( string( "common/animation/cccc.animclip" ), AnimationSetTestUtil::findPath( animationSet, "harvest" ) );
}

/**
 * @brief [AnimationSetTest] 잘못된 줄은 그 줄을 빼고 읽지 않고 셋을 비운다 — 경로와 셋 둘 다 · 둘 다 없음 · 같은 이름 둘 · 이름의 경로 · 없는 클립 · 모르는 속성
 */
SW_TEST_CASE( AnimationSetTest, RejectsBrokenLines )
{
    AnimationSet animationSet;
    SW_EXPECT_LOG( "AnimationSet.ClipNeedsOneSource" );
    SW_EXPECT_FALSE( animationSet.loadFromDetachedText( R"(<AnimationSet formatVersion="0"><clip name="a" path="x.animclip" set="y.animset.xml"/></AnimationSet>)", "<test>" ) );
    SW_EXPECT_FALSE( animationSet.loadFromDetachedText( R"(<AnimationSet formatVersion="0"><clip name="a"/></AnimationSet>)", "<test>" ) );
    SW_EXPECT_LOG( "AnimationSet.DuplicateClip" );
    SW_EXPECT_FALSE( animationSet.loadFromDetachedText( R"(<AnimationSet formatVersion="0"><clip name="a" path="x.animclip"/><clip name="A" path="y.animclip"/></AnimationSet>)", "<test>" ) );
    SW_EXPECT_LOG( "AnimationSet.NameHasPath" );
    SW_EXPECT_FALSE( animationSet.loadFromDetachedText( R"(<AnimationSet formatVersion="0"><clip name="a/b" path="x.animclip"/></AnimationSet>)", "<test>" ) );
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_FALSE( animationSet.loadFromDetachedText( R"(<AnimationSet formatVersion="0"><clip name="a" path="x.animclip" speed="2"/></AnimationSet>)", "<test>" ) );
    SW_EXPECT_LOG( "AssetRef.WrongType" );        // 다른 종류의 파일을 가리키면 읽지 않는다
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" ); // 칸 읽기가 그 원소 · 칸 자리를 함께 알린다
    SW_EXPECT_FALSE( animationSet.loadFromDetachedText( R"(<AnimationSet formatVersion="0"><clip name="a" path="x.mesh"/></AnimationSet>)", "<test>" ) );
    SW_EXPECT_TRUE( animationSet.getEntries().empty() );

    const test::ScopedScratchDomain domain;
    const string                    base = AnimationSetTestUtil::writeBaseSet( domain, "base.animset.xml" );
    SW_EXPECT_LOG( "AnimationSet.ClipNotInSet" );
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<AnimationSet formatVersion=\"0\"><clip name=\"run\" set=\"%#\"/></AnimationSet>", base );
    SW_EXPECT_FALSE( animationSet.loadFromDetachedText( xml.view(), "<test>" ) );
}

/**
 * @brief [AnimationSetTest] 교체표 — 바탕의 줄을 빼고(`_op="Remove"`), 경로 줄을 셋 줄로 바꾸려면 `_op="Replace"` 다(칸을 합치면 둘 다 남아 오류다)
 */
SW_TEST_CASE( AnimationSetTest, ChildRemovesAndReplacesBaseLines )
{
    const test::ScopedScratchDomain domain;
    const string                    base = AnimationSetTestUtil::writeBaseSet( domain, "base.animset.xml" );
    AnimationSet                    other;
    other.setClip( "sprint", "common/animation/cccc.animclip" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "other.animset.xml" ), other.saveToString() ).has_value() );
    const string otherID = test::ScopedScratchDomain::makeID( "other.animset.xml" ).str();

    StringBuilder<constant::buffer::kMax512> text;
    text.appendFormat( "<AnimationSet formatVersion=\"0\" _base=\"%#\"><clip name=\"idle\" _op=\"Remove\" /><clip name=\"walk\" _op=\"Replace\" set=\"%#\" source=\"sprint\" /></AnimationSet>", base,
                       otherID );
    AnimationSet animationSet;
    SW_REQUIRE_TRUE( animationSet.loadFromDetachedText( text.view(), "<test>" ) );
    SW_EXPECT_TRUE( animationSet.findClipPath( hashed_string( "idle" ) ) == nullptr );
    SW_EXPECT_EQUAL( string( "common/animation/cccc.animclip" ), AnimationSetTestUtil::findPath( animationSet, "walk" ) );

    SW_EXPECT_LOG( "AnimationSet.ClipNeedsOneSource" );
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<AnimationSet formatVersion=\"0\" _base=\"%#\"><clip name=\"walk\" set=\"%#\" source=\"sprint\" /></AnimationSet>", base, otherID );
    SW_EXPECT_FALSE( animationSet.loadFromDetachedText( xml.view(), "<test>" ) );
}

/**
 * @brief [AnimationSetTest] 바탕 사슬이 돌면 공통 상속이 오류로 멈추고, `set` 사슬이 돌면 읽는 중인 파일을 다시 여는 자리에서 멈춘다
 */
SW_TEST_CASE( AnimationSetTest, LoopsStopWithAnError )
{
    const test::ScopedScratchDomain          domain;
    const string                             self = test::ScopedScratchDomain::makeID( "loop.animset.xml" ).str();
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<AnimationSet formatVersion=\"0\" _base=\"%#\"/>", self );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "loop.animset.xml" ), xml.view() ).has_value() );
    SW_EXPECT_LOG( "DataInheritance.Cycle" );
    SW_EXPECT_TRUE( SharedAssetCache<AnimationSet>::load( test::ScopedScratchDomain::makeID( "loop.animset.xml" ).view() ).snapshot() == nullptr );

    const string                             selfSet = test::ScopedScratchDomain::makeID( "setloop.animset.xml" ).str();
    StringBuilder<constant::buffer::kMax256> setXML;
    setXML.appendFormat( "<AnimationSet formatVersion=\"0\"><clip name=\"a\" set=\"%#\"/></AnimationSet>", selfSet );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "setloop.animset.xml" ), setXML.view() ).has_value() );
    SW_EXPECT_LOG( "AnimationSet.ChainLoop" );
    SW_EXPECT_TRUE( SharedAssetCache<AnimationSet>::load( test::ScopedScratchDomain::makeID( "setloop.animset.xml" ).view() ).snapshot() == nullptr );
}

/**
 * @brief [AnimationSetTest] 줄마다 같은 셋을 빌려도 그 셋은 한 번만 읽는다. 층마다 여섯 줄 · 일곱 층이면 다시 읽을 때 6^7 번이다
 */
SW_TEST_CASE( AnimationSetTest, WideSetChainReadsEachFileOnce )
{
    const test::ScopedScratchDomain domain;
    const string                    clipID      = AnimationSetTestUtil::writeClip( domain, "wide.animclip" ); // 캐시로 읽는 셋은 클립도 읽는다 — 있는 클립을 가리킨다
    constexpr uint32                kLayerCount = 7;
    constexpr uint32                kLineCount  = 6;
    StringBuilder<constant::buffer::kMax64> leafName;
    leafName.appendFormat( "layer%#.animset.xml", kLayerCount );
    AnimationSet leaf;
    for ( uint32 line = 0; line < kLineCount; ++line )
    {
        StringBuilder<constant::buffer::kMax64> clipName;
        clipName.appendFormat( "c%#", line );
        leaf.setClip( clipName.view(), clipID );
    }
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( leafName.c_str() ), leaf.saveToString() ).has_value() );
    for ( uint32 layer = kLayerCount; layer-- > 0; )
    {
        StringBuilder<constant::buffer::kMax64> nextName;
        nextName.appendFormat( "layer%#.animset.xml", layer + 1 );
        const string                            nextID = test::ScopedScratchDomain::makeID( nextName.c_str() ).str();
        StringBuilder<constant::buffer::kMax4096> xml;
        xml.append( "<AnimationSet formatVersion=\"0\">" );
        for ( uint32 line = 0; line < kLineCount; ++line )
        {
            xml.appendFormat( "<clip name=\"c%#\" set=\"%#\"/>", line, nextID );
        }
        xml.append( "</AnimationSet>" );
        StringBuilder<constant::buffer::kMax64> name;
        name.appendFormat( "layer%#.animset.xml", layer );
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( name.c_str() ), xml.view() ).has_value() );
    }
    const SharedAssetRef<AnimationSet> root = SharedAssetCache<AnimationSet>::load( test::ScopedScratchDomain::makeID( "layer0.animset.xml" ).view() );
    const shared_ptr<const AnimationSet> pRoot = root.snapshot();
    SW_REQUIRE_TRUE( pRoot != nullptr );
    SW_EXPECT_EQUAL( size_t{ kLineCount }, pRoot->getEntries().size() );
}

/**
 * @brief [AnimationSetTest] 캐시로 받은 셋을 쥔 동안 그 클립은 캐시에 있다 — 클립 파일을 지운 뒤에도 이름으로 트는 클립을 받는다(플레이 중에 파일을 읽지 않는다)
 * @details 결함: 그래프에 없는 클립은 처음 트는 프레임에 게임 스레드가 읽었다(페어드 · 래그돌 · 레이어 · 시퀀서).
 *          변이: `AnimationSet::loadFromAsset` 이 클립을 쥐지 않으면 지운 파일을 읽으려다 진다.
 */
SW_TEST_CASE( AnimationSetTest, CachedSetHoldsItsClips )
{
    const test::ScopedScratchDomain domain;
    AnimationSet                    written;
    written.setClip( "flinch", AnimationSetTestUtil::writeClip( domain, "held_flinch.animclip" ) );
    written.setClip( "getup", AnimationSetTestUtil::writeClip( domain, "held_getup.animclip" ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "held.animset.xml" ), written.saveToString() ).has_value() );
    const shared_ptr<const AnimationSet> pSet = SharedAssetCache<AnimationSet>::load( test::ScopedScratchDomain::makeID( "held.animset.xml" ).view() ).snapshot();
    SW_REQUIRE_TRUE( pSet != nullptr );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pSet->getEntries().size() );
    for ( const utf8* pFile : { "held_flinch.animclip", "held_getup.animclip" } )
    {
        SW_REQUIRE_TRUE( FileUtil::removeFile( domain.makeDiskPath( pFile ) ).has_value() );
    }
    for ( const AnimationSet::Entry& entry : pSet->getEntries() )
    {
        SW_EXPECT_TRUE( SharedAssetCache<AnimationClip>::load( entry._clipPath ).snapshot() != nullptr );
    }
}

/** @brief [AnimationSetTest] 덮는 셋은 자기에게 있는 이름만 바꾸고 나머지는 몸의 셋이다. 뒤의 셋이 이기고, 비우면 몸의 셋으로 돌아간다 */
SW_TEST_CASE( AnimationSetTest, OverrideSetsReplaceOnlyTheirOwnClips )
{
    const test::ScopedScratchDomain domain;
    const string                    bodyClipID      = AnimationSetTestUtil::writeClip( domain, "walk.animclip" );
    const string                    idleID      = AnimationSetTestUtil::writeClip( domain, "idle.animclip" );
    const string                    armorClipID  = AnimationSetTestUtil::writeClip( domain, "armorwalk.animclip" );
    const string                    swordClipID = AnimationSetTestUtil::writeClip( domain, "swordwalk.animclip" );
    const auto                      writeSet    = [&domain]( const utf8* pFileName, const AnimationSet& animationSet )
    {
        SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFileName ), animationSet.saveToString() ).has_value() );
        return test::ScopedScratchDomain::makeID( pFileName );
    };
    AnimationSet body;
    body.setClip( "walk", bodyClipID );
    body.setClip( "idle", idleID );
    AnimationSet armor;
    armor.setClip( "walk", armorClipID );
    AnimationSet sword;
    sword.setClip( "walk", swordClipID );
    const AssetRef<AnimationSet> bodySet{ writeSet( "body.animset.xml", body ).view() };
    const hashed_string          armorSet( writeSet( "armor.animset.xml", armor ).view() );
    const hashed_string          swordSet( writeSet( "sword.animset.xml", sword ).view() );

    AnimationClipTable table;
    SW_EXPECT_TRUE( table.setOverrides( vector<hashed_string>{ armorSet } ) );
    SW_EXPECT_FALSE( table.setOverrides( vector<hashed_string>{ armorSet } ) ); // 같으면 다시 읽지 않는다
    table.loadSet( bodySet );
    SW_EXPECT_EQUAL( armorClipID, table.makeClipPath( hashed_string( "walk" ) ) );
    SW_EXPECT_EQUAL( idleID, table.makeClipPath( hashed_string( "idle" ) ) );

    SW_EXPECT_TRUE( table.setOverrides( vector<hashed_string>{ armorSet, swordSet } ) );
    table.loadSet( bodySet );
    SW_EXPECT_EQUAL( swordClipID, table.makeClipPath( hashed_string( "walk" ) ) );

    SW_EXPECT_TRUE( table.setOverrides( vector<hashed_string>{} ) );
    table.loadSet( bodySet );
    SW_EXPECT_EQUAL( bodyClipID, table.makeClipPath( hashed_string( "walk" ) ) );
}

/** @brief [AnimationSetTest] 쿠킹 · 가져오기의 사본 읽기는 클립을 읽지 않는다 — 아직 굽지 않은 클립을 가리켜도 오류가 없다 */
SW_TEST_CASE( AnimationSetTest, CopyDoesNotReadClips )
{
    const test::ScopedScratchDomain domain;
    const string                    base = AnimationSetTestUtil::writeBaseSet( domain, "copy.animset.xml" ); // 없는 클립 둘
    AnimationSet                    animationSet;
    SW_REQUIRE_TRUE( animationSet.loadCopyFromAsset( AssetID{ base } ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, animationSet.getEntries().size() );
}

/**
 * @brief [AnimationSetTest] 한 셋이 `set` 으로 여는 서로 다른 파일 수에 상한이 있다
 */
SW_TEST_CASE( AnimationSetTest, TooManyChainedSetsStopWithAnError )
{
    const test::ScopedScratchDomain          domain;
    StringBuilder<constant::buffer::kMax4096> xml;
    xml.append( "<AnimationSet formatVersion=\"0\">" );
    for ( uint64 index = 0; index <= AnimationSet::kChainLimits._maxCount; ++index )
    {
        StringBuilder<constant::buffer::kMax64> name;
        name.appendFormat( "part%#.animset.xml", index );
        AnimationSet part;
        part.setClip( "a", "common/animation/aaaa.animclip" );
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( name.c_str() ), part.saveToString() ).has_value() );
        xml.appendFormat( "<clip name=\"c%#\" set=\"%#\" source=\"a\"/>", index, test::ScopedScratchDomain::makeID( name.c_str() ).str() );
    }
    xml.append( "</AnimationSet>" );
    AnimationSet animationSet;
    SW_EXPECT_LOG( "AnimationSet.TooManyChainedSets" );
    SW_EXPECT_FALSE( animationSet.loadFromDetachedText( xml.view(), "<test>" ) );
}

SW_TEST_FILE_END()

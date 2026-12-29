// 시퀀스 애셋(오브젝트 없이) — 종류 표, 칸 규칙, 바인딩 id, 키 트랙 키 찍기 · 지우기 · 옮기기, 읽기 실패 때 남는 것 없음, 프레임 번호 한도.
#include "pch.h"

#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Gameplay/Sequencer/SequenceAssetTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSequenceAsset )

using namespace sw;

namespace
{
    /** @struct SequenceTrackItemTestAccess @brief `SequenceTrackItem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SequenceTrackItemTestAccess
    {
        static constexpr const utf8* kHasField = "hasField";

        static bool hasField( const SequenceTrackItem& self, SequenceItemField field ) { return test::ReflectedMethod<bool( SequenceItemField )>::call( self, kHasField, field ); }
    };
} // namespace

/**
 * @brief [SequencerTest] 종류 표가 종류마다 한 줄이고, 표에 없는 정수는 nullptr 이다
 */
SW_TEST_CASE( SequencerTest, ItemTypeTableCoversEveryType )
{
    for ( int32 typeIndex = 0; typeIndex < static_cast<int32>( SequenceItemType::Count ); ++typeIndex )
    {
        const SequenceItemTypeInfo* pInfo = SequenceAsset::findItemTypeInfo( static_cast<SequenceItemType>( typeIndex ) );
        SW_REQUIRE_NOT_NULL( pInfo );
        SW_EXPECT_EQUAL( typeIndex, static_cast<int32>( pInfo->_type ) );
    }
    // 에디터 트랙 이름은 리플렉션 enum 이름이다.
    SW_EXPECT_EQUAL( string( "Clip" ), string( EnumNameCache::getEnumName( SequenceItemType::Clip ) ) );
    SW_EXPECT_EQUAL( string( "Event" ), string( EnumNameCache::getEnumName( SequenceItemType::Event ) ) );
    SW_EXPECT_EQUAL( string( "CameraCut" ), string( EnumNameCache::getEnumName( SequenceItemType::CameraCut ) ) );
    SW_EXPECT_EQUAL( string( "Subtitle" ), string( EnumNameCache::getEnumName( SequenceItemType::Subtitle ) ) );
    SW_EXPECT_NULL( SequenceAsset::findItemTypeInfo( SequenceItemType::Count ) );
    SW_EXPECT_NULL( SequenceAsset::findItemTypeInfo( static_cast<SequenceItemType>( -1 ) ) );
}

/**
 * @brief [SequencerTest] 표의 모든 줄은 필수 칸이 허용 칸 안이고, 구간 처리기가 있는 종류는 애니메이션 · 소리 · 자막이다
 */
SW_TEST_CASE( SequencerTest, TypeTableRowsAreConsistent )
{
    for ( uint32 typeIndex = 0; typeIndex < SequenceAssetTestAccess::getItemTypeCount(); ++typeIndex )
    {
        const SequenceItemTypeInfo* pInfo = SequenceAsset::findItemTypeInfo( static_cast<SequenceItemType>( typeIndex ) );
        SW_REQUIRE_NOT_NULL( pInfo );
        SW_EXPECT_EQUAL( 0, static_cast<int32>( pInfo->_requiredProperties & ~pInfo->_allowedProperties ) );
        const bool bSpanType = pInfo->_type == SequenceItemType::Animation || pInfo->_type == SequenceItemType::Audio || pInfo->_type == SequenceItemType::Subtitle;
        SW_EXPECT_EQUAL( bSpanType, pInfo->_pSpanHandler != nullptr );
    }
}

/**
 * @brief [SequencerTest] 같은 프레임에 키를 다시 찍으면 값만 바뀌고, 키 프레임은 채널을 겹쳐 하나로 세며, 지우면 모든 채널에서 빠진다
 */
SW_TEST_CASE( SequencerTest, KeyTrackSetKeyReplacesAndRemovesAcrossChannels )
{
    SequenceKeyTrack track{};
    track._type = SequenceTrackType::Transform;
    track.fitChannelsToType();
    SW_REQUIRE_EQUAL( size_t( kSequenceTransformChannelCount ), track._listChannel.size() );

    float32 arrValue[kSequenceTransformChannelCount] = { 1.0f, 2.0f, 3.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f };
    SW_EXPECT_TRUE( track.setKey( 10.0f, arrValue ) );
    arrValue[0] = 5.0f;
    SW_EXPECT_TRUE( track.setKey( 10.2f, arrValue ) ); // 반 프레임 안 — 같은 키
    (void)track.setChannelKey( 1, 30.0f, 7.0f );                     // 채널 하나에만

    SW_EXPECT_EQUAL( size_t( 1 ), track._listChannel[0]._listKey.size() );
    SW_EXPECT_NEAR( 5.0f, track.evaluateChannel( 0, 10.0f ).value(), 0.0001f );
    vector<float32> listFrame;
    track.collectKeyFrames( listFrame );
    SW_REQUIRE_EQUAL( size_t( 2 ), listFrame.size() );
    SW_EXPECT_TRUE( track.hasKeyAt( 30.0f ) );
    SW_EXPECT_TRUE( track.findChannelKey( 0, 30.0f ).has_value() == false );

    SW_EXPECT_TRUE( track.removeKeysAt( 10.0f ) );
    SW_EXPECT_TRUE( track._listChannel[0]._listKey.empty() );
    SW_EXPECT_EQUAL( size_t( 1 ), track._listChannel[1]._listKey.size() );
    SW_EXPECT_FALSE( track.removeKeysAt( 10.0f ) );
}

/**
 * @brief [SequencerTest] 값 수가 채널 수와 다르면 키를 찍지 않는다 — 앞 채널만 찍힌 키가 남지 않는다
 */
SW_TEST_CASE( SequencerTest, SetKeyRefusesAValueCountOtherThanTheChannelCount )
{
    SequenceKeyTrack track{};
    track._type = SequenceTrackType::CameraLens;
    track.fitChannelsToType();
    const float32 arrValue[kSequenceTransformChannelCount] = { 0.8f, 5.0f, 2.8f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    SW_EXPECT_FALSE( track.setKey( 10.0f, span<const float32>( arrValue, 2 ) ) );
    SW_EXPECT_FALSE( track.setKey( 10.0f, arrValue ) ); // 아홉 칸 — 렌즈는 다섯 채널
    SW_EXPECT_FALSE( track.hasKeyAt( 10.0f ) );
    SW_EXPECT_TRUE( track.setKey( 10.0f, span<const float32>( arrValue, kSequenceLensChannelCount ) ) );
    SW_EXPECT_TRUE( track.findChannelKey( 4, 10.0f ).has_value() );
}

/**
 * @brief [SequencerTest] 키를 옮기면 모든 채널의 그 프레임 키가 함께 옮겨지고, 놓은 자리의 키는 덮인다(렌즈 트랙 — 채널 다섯)
 */
SW_TEST_CASE( SequencerTest, MoveKeysCarriesEveryChannel )
{
    SequenceKeyTrack track{};
    track._type = SequenceTrackType::CameraLens;
    track.fitChannelsToType();
    SW_REQUIRE_EQUAL( size_t( kSequenceLensChannelCount ), track._listChannel.size() );
    const float32 arrValue[kSequenceLensChannelCount] = { 0.8f, 5.0f, 2.8f, 0.0f, 0.0f };
    SW_EXPECT_TRUE( track.setKey( 10.0f, arrValue ) );
    (void)track.setChannelKey( 1, 20.0f, 9.0f );

    SW_EXPECT_TRUE( track.moveKeysAt( 10.0f, 20.0f ) );
    SW_EXPECT_FALSE( track.hasKeyAt( 10.0f ) );
    SW_EXPECT_NEAR( 5.0f, track.evaluateChannel( 1, 20.0f ).value(), 1e-4f ); // 놓은 자리의 9 를 덮었다
    SW_EXPECT_NEAR( 2.8f, track.evaluateChannel( 2, 20.0f ).value(), 1e-4f );
    SW_EXPECT_EQUAL( size_t( 1 ), track._listChannel[1]._listKey.size() );
    SW_EXPECT_FALSE( track.moveKeysAt( 33.0f, 40.0f ) );
    SW_EXPECT_TRUE( string( track.getChannelName( 2 ) ) == "Aperture" );
}

/**
 * @brief [SequencerTest] 파싱이 실패하면 애셋은 부르기 전 시퀀스 그대로다
 * @details 새 시퀀스에 읽고 통과해야 옮긴다(`ReflectedXMLFile::loadAsset`). 칸 일부만 바뀐 시퀀스가 남지 않고, 핫 리로드가 지면 쓰던 시퀀스를 잃지 않는다.
 */
SW_TEST_CASE( SequencerTest, FailedParseKeepsThePreviousSequence )
{
    SW_EXPECT_LOG( "Xml.ParseError" );
    SW_EXPECT_LOG( "Serialization.NotRead" );
    SequenceAsset asset;
    asset._frameMin = 5;
    asset._frameMax = 30;
    asset._note     = "previous sequence";
    asset._listItem.push_back( SequenceTrackItem{} );

    SW_EXPECT_FALSE( asset.loadFromDetachedText( "<SequenceAsset _frameMin=\"0\" this is not xml" ) );
    SW_EXPECT_EQUAL( size_t( 1 ), asset._listItem.size() );
    SW_EXPECT_EQUAL( string( "previous sequence" ), asset._note );
    SW_EXPECT_EQUAL( 5, asset._frameMin );
    SW_EXPECT_EQUAL( 30, asset._frameMax );
}

/**
 * @brief [SequencerTest] 파일이 준 프레임 번호가 `kSequenceFrameLimit` 밖이거나 끝이 시작보다 앞이면 읽지 않는다
 * @details 프레임 번호는 파일에서 온다. int32 최대값이 그대로 들어오면 `_frameMax - _frameMin` 과 트랙의 `_end - _start` 가 부호 있는 넘침이 된다.
 *          잘린 값은 파일이 말한 값이 아니므로 읽기 오류로 멈춘다.
 */
SW_TEST_CASE( SequencerTest, OutOfRangeFrameNumbersAreRejected )
{
    SW_EXPECT_LOG( "Sequence.FrameOutOfRange" );
    SW_EXPECT_LOG( "Sequence.FrameOrder" );
    SequenceAsset asset;
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<SequenceAsset _frameMin="2147483647" _frameMax="0" _whenFinished="RestoreState" />)" ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText(
        R"(<SequenceAsset _frameMin="0" _frameMax="10" _whenFinished="RestoreState"><_listItem><SequenceTrackItem _name="Wide" _start="2147483647" _end="-2147483648" _type="Event" /></_listItem></SequenceAsset>)" ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<SequenceAsset _frameMin="10" _frameMax="10" _whenFinished="RestoreState" />)" ) );
    SW_EXPECT_TRUE( asset._listItem.empty() );
    SW_EXPECT_EQUAL( 0, asset._frameMin );
    SW_EXPECT_EQUAL( 100, asset._frameMax );
}

/**
 * @brief [SequencerTest] 프레임 한도는 2^24 다 — 그 위의 키 시각은 float32 로 정확한 정수가 아니어서 반 프레임 허용치로 키를 가를 수 없다
 */
SW_TEST_CASE( SequencerTest, FrameLimitKeepsKeyTimesExactInFloat32 )
{
    SW_EXPECT_LOG( "Sequence.FrameOutOfRange" );
    static_assert( static_cast<int32>( static_cast<float32>( kSequenceFrameLimit - 1 ) ) == kSequenceFrameLimit - 1, "한도 안의 정수 프레임은 float32 로 정확하다" );
    SequenceAsset asset;
    SW_EXPECT_TRUE( asset.loadFromDetachedText( R"(<SequenceAsset _frameMin="0" _frameMax="16777216" _whenFinished="RestoreState" />)" ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<SequenceAsset _frameMin="0" _frameMax="16777217" _whenFinished="RestoreState" />)" ) );
    SW_EXPECT_EQUAL( 16777216, asset._frameMax );
}

/**
 * @brief [SequencerTest] 항목 구간은 거꾸로일 수 없고 시퀀스 안이어야 하며, 머리 · 꼬리 섞임은 각각 구간 길이 이하다(둘이 겹치는 것은 된다)
 */
SW_TEST_CASE( SequencerTest, ItemSpansMustBeOrderedInsideAndFitTheirEase )
{
    SW_EXPECT_LOG( "Sequence.ItemFrameOrder" );
    SW_EXPECT_LOG( "Sequence.ItemOutsideSequence" );
    SW_EXPECT_LOG( "Sequence.ItemEaseTooLong" );
    const auto makeXML = []( const utf8* pItemAttributes )
    {
        string xml = R"(<SequenceAsset _frameMin="0" _frameMax="100" _whenFinished="RestoreState"><_listItem><SequenceTrackItem _name="Cue" _type="Event" )";
        xml += pItemAttributes;
        xml += " /></_listItem></SequenceAsset>";
        return xml;
    };
    SequenceAsset asset;
    SW_EXPECT_FALSE( asset.loadFromDetachedText( makeXML( R"(_start="20" _end="10")" ) ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( makeXML( R"(_start="90" _end="120")" ) ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( makeXML( R"(_start="10" _end="20" _easeInFrames="11")" ) ) );
    SW_EXPECT_TRUE( asset._listItem.empty() );
    SW_EXPECT_TRUE( asset.loadFromDetachedText( makeXML( R"(_start="10" _end="20" _easeInFrames="8" _easeOutFrames="8")" ) ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), asset._listItem.size() );
    SW_EXPECT_EQUAL( 11, asset._listItem[0].getFrameCount() );
    SW_EXPECT_TRUE( asset._listItem[0].containsFrame( 20 ) );
    SW_EXPECT_FALSE( asset._listItem[0].containsFrame( 21 ) );
}

/**
 * @brief [SequencerTest] 항목 · 트랙 · 바인딩 수와 채널 키 수에 상한이 있다(모드 · 외부 XML 이 입력이다)
 */
SW_TEST_CASE( SequencerTest, EntryCountsAreCapped )
{
    SW_EXPECT_LOG( "Sequence.TooManyEntries" );
    string xml = R"(<SequenceAsset _frameMin="0" _frameMax="100" _whenFinished="RestoreState"><_listItem>)";
    for ( uint32 itemIndex = 0; itemIndex <= kSequenceMaxItems; ++itemIndex )
    {
        xml += R"(<SequenceTrackItem _name="Cue" _type="Event" _start="1" _end="2" />)";
    }
    xml += "</_listItem></SequenceAsset>";
    SequenceAsset asset;
    SW_EXPECT_FALSE( asset.loadFromDetachedText( xml ) );
    SW_EXPECT_TRUE( asset._listItem.empty() );
}

/**
 * @brief [SequencerTest] 렌즈 트랙의 화각 키는 카메라가 받는 범위(`CameraFieldOfView::kMinRadians` .. `kMaxRadians`) 안이어야 읽힌다
 */
SW_TEST_CASE( SequencerTest, LensFieldOfViewKeysMustBeInTheCameraRange )
{
    SW_EXPECT_LOG( "Sequence.LensFieldOfViewRange" );
    const auto makeXML = []( const utf8* pFieldOfView )
    {
        string xml = R"(<SequenceAsset _frameMin="0" _frameMax="100" _nextBindingID="2" _whenFinished="RestoreState"><_listBinding><SequenceBinding _id="1" _name="Cam" /></_listBinding>)"
                     R"(<_listTrack><SequenceKeyTrack _name="Lens" _binding="1" _type="CameraLens"><_listChannel><FloatCurve><_listKey><FloatCurveKey _time="0" _value=")";
        xml += pFieldOfView;
        xml += R"(" /></_listKey></FloatCurve><FloatCurve><_listKey /></FloatCurve><FloatCurve><_listKey /></FloatCurve><FloatCurve><_listKey /></FloatCurve>)"
               R"(<FloatCurve><_listKey /></FloatCurve></_listChannel></SequenceKeyTrack></_listTrack></SequenceAsset>)";
        return xml;
    };
    SequenceAsset asset;
    SW_EXPECT_FALSE( asset.loadFromDetachedText( makeXML( "0" ) ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( makeXML( "3.2" ) ) );
    SW_EXPECT_TRUE( asset.loadFromDetachedText( makeXML( "0.8" ) ) );
}

/**
 * @brief [SequencerTest] 끝내기 계약(`_whenFinished`)은 파일마다 적는다 — 빠지면 읽기 오류다(계약을 고르지 않은 시퀀스가 없다)
 */
SW_TEST_CASE( SequencerTest, FinishPolicyIsRequired )
{
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SequenceAsset asset;
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<SequenceAsset _frameMin="0" _frameMax="10" />)" ) );
    SW_EXPECT_TRUE( asset.loadFromDetachedText( R"(<SequenceAsset _frameMin="0" _frameMax="10" _whenFinished="KeepState" />)" ) );
    SW_EXPECT_TRUE( asset._whenFinished == SequenceFinishPolicy::KeepState );
}

// 칸의 규칙은 종류 표 한 곳이다 - 파일 읽기와 에디터가 함께 본다. 종류마다 어떤 칸이 필수 · 허용인지를 못 박는다.
SW_TEST_CASE( SequencerTest, FieldIssueFollowsTheItemType )
{
    SequenceTrackItem item{};
    SequenceItemField field = SequenceItemField::Count;
    SW_EXPECT_TRUE( item.findFieldIssue( &field ) == SequenceItemFieldIssue::MissingField ); // 클립은 대상 바인딩이 필수다
    SW_EXPECT_TRUE( field == SequenceItemField::Binding );
    item._binding = 1;
    SW_EXPECT_TRUE( item.findFieldIssue() == SequenceItemFieldIssue::None );

    item._spawnPrefab = "a.prefab.xml";
    SW_EXPECT_TRUE( item.findFieldIssue( &field ) == SequenceItemFieldIssue::FieldNotAllowed );
    SW_EXPECT_TRUE( field == SequenceItemField::Prefab );
    item._spawnPrefab.clear();
    item._type    = SequenceItemType::Event;
    item._binding = kSequenceNoBinding; // 이벤트는 대상이 없어도 된다
    SW_EXPECT_TRUE( item.findFieldIssue() == SequenceItemFieldIssue::None );

    item._type    = SequenceItemType::Spawn;
    item._binding = 2;
    SW_EXPECT_TRUE( item.findFieldIssue( &field ) == SequenceItemFieldIssue::MissingField );
    SW_EXPECT_TRUE( field == SequenceItemField::Prefab );
    item._spawnPrefab = "a.prefab.xml";
    SW_EXPECT_TRUE( item.findFieldIssue() == SequenceItemFieldIssue::None );

    item._type = SequenceItemType::Appearance;
    SW_EXPECT_TRUE( item.findFieldIssue() == SequenceItemFieldIssue::FieldNotAllowed ); // 프리팹이 남았다
    item._spawnPrefab.clear();
    SW_EXPECT_TRUE( item.findFieldIssue() == SequenceItemFieldIssue::MissingField );
    item._preset = "wet";
    SW_EXPECT_TRUE( item.findFieldIssue() == SequenceItemFieldIssue::None );

    item._type = SequenceItemType::Subtitle;
    item._preset.clear();
    SW_EXPECT_TRUE( item.findFieldIssue( &field ) == SequenceItemFieldIssue::MissingField );
    SW_EXPECT_TRUE( field == SequenceItemField::Text );
    item._text = "Cinematic.Line1";
    SW_EXPECT_TRUE( item.findFieldIssue() == SequenceItemFieldIssue::None );

    item._type = SequenceItemType::Count;
    SW_EXPECT_TRUE( item.findFieldIssue() == SequenceItemFieldIssue::UnknownType );
}

/**
 * @brief [SequencerTest] 바인딩 id 는 유일하고 `_nextBindingID` 아래이며, 항목 · 트랙이 가리키는 id 는 시퀀스에 있어야 읽힌다. 옛 이름 칸(`_targetObject`)은 모르는 속성이다
 */
SW_TEST_CASE( SequencerTest, BindingIdsAreCheckedOnRead )
{
    SequenceAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromDetachedText(
        R"(<SequenceAsset _frameMin="0" _frameMax="10" _nextBindingID="3" _whenFinished="RestoreState"><_listBinding><SequenceBinding _id="1" _name="Hero" /><SequenceBinding _id="2" _name="Cam" /></_listBinding><_listItem><SequenceTrackItem _name="Show" _binding="1" _type="Clip" /><SequenceTrackItem _name="Cut" _binding="2" _type="CameraCut" /></_listItem></SequenceAsset>)" ) );
    SW_EXPECT_TRUE( asset.findBinding( 2 ) != nullptr );
    SW_EXPECT_EQUAL( 1u, asset.countBindingUses( 1 ) );
    SW_EXPECT_EQUAL( 3u, asset.addBinding( "New" ) ); // 다음 id 는 다시 쓰지 않는다
    SW_EXPECT_EQUAL( 4u, asset._nextBindingID );
    const string written = asset.toXML();
    SW_EXPECT_TRUE( asset.loadFromDetachedText( written ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, asset._listBinding.size() );

    SW_EXPECT_LOG( "SequenceAsset.BindingIDDuplicate" );
    SW_EXPECT_FALSE( asset.loadFromDetachedText(
        R"(<SequenceAsset _frameMin="0" _frameMax="10" _nextBindingID="3" _whenFinished="RestoreState"><_listBinding><SequenceBinding _id="1" _name="A" /><SequenceBinding _id="1" _name="B" /></_listBinding></SequenceAsset>)" ) );
    SW_EXPECT_LOG( "SequenceAsset.BindingIDRange" );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<SequenceAsset _frameMin="0" _frameMax="10" _nextBindingID="2" _whenFinished="RestoreState"><_listBinding><SequenceBinding _id="5" _name="A" /></_listBinding></SequenceAsset>)" ) );
    SW_EXPECT_LOG( "SequenceAsset.ItemBindingUnknown" );
    SW_EXPECT_FALSE(
        asset.loadFromDetachedText( R"(<SequenceAsset _frameMin="0" _frameMax="10" _whenFinished="RestoreState"><_listItem><SequenceTrackItem _name="Show" _binding="7" _type="Clip" /></_listItem></SequenceAsset>)" ) );
    SW_EXPECT_LOG( "SequenceAsset.TrackBindingUnknown" );
    SW_EXPECT_FALSE( asset.loadFromDetachedText(
        R"(<SequenceAsset _frameMin="0" _frameMax="10" _whenFinished="RestoreState"><_listTrack><SequenceKeyTrack _name="Move" _binding="4" _type="Property"><_listChannel><FloatCurve><_listKey /></FloatCurve></_listChannel></SequenceKeyTrack></_listTrack></SequenceAsset>)" ) );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_FALSE(
        asset.loadFromDetachedText( R"(<SequenceAsset _frameMin="0" _frameMax="10" _whenFinished="RestoreState"><_listItem><SequenceTrackItem _name="Old" _targetObject="Hero" _type="Event" /></_listItem></SequenceAsset>)" ) );
}

/** @brief [SequencerTest] 스폰의 프리팹 칸은 다른 종류의 에셋 경로를 받지 않고(값 그대로), 바인딩은 글 칸이 아니다 */
SW_TEST_CASE( SequencerTest, PrefabFieldTakesOnlyPrefabs )
{
    SequenceTrackItem item{};
    SW_EXPECT_TRUE( item.setFieldText( SequenceItemField::Prefab, "a.prefab.xml" ) );
    SW_EXPECT_TRUE( item.getFieldText( SequenceItemField::Prefab ) == "a.prefab.xml" );
    SW_EXPECT_LOG( "AssetRef.WrongType" );
    SW_EXPECT_FALSE( item.setFieldText( SequenceItemField::Prefab, "a.material" ) );
    SW_EXPECT_TRUE( item.getFieldText( SequenceItemField::Prefab ) == "a.prefab.xml" );
    SW_EXPECT_TRUE( item.setFieldText( SequenceItemField::Prefab, "" ) );
    SW_EXPECT_FALSE( SequenceTrackItemTestAccess::hasField( item, SequenceItemField::Prefab ) );
    SW_EXPECT_FALSE( item.setFieldText( SequenceItemField::Binding, "1" ) );
    SW_EXPECT_TRUE( item.setFieldText( SequenceItemField::Preset, "wet" ) );
    SW_EXPECT_TRUE( item._preset == "wet" );
}

/**
 * @brief [SequencerTest] 바인딩 창은 스폰 바인딩을 스폰한 오브젝트로, 나머지를 씬의 표로 푼다 — 스폰 바인딩은 표에 칸이 있어도 표를 보지 않는다(이름으로 찾지 않는다)
 */
SW_TEST_CASE( SequencerTest, BindingViewPrefersSpawnedObjects )
{
    SequenceAsset asset;
    asset._whenFinished      = SequenceFinishPolicy::RestoreState;
    const uint32      heroID = asset.addBinding( "Hero" );
    const uint32      propID = asset.addBinding( "Prop" );
    SequenceTrackItem spawn{};
    spawn._type        = SequenceItemType::Spawn;
    spawn._binding     = propID;
    spawn._spawnPrefab = "a.prefab.xml";
    asset._listItem.push_back( spawn );

    vector<SequenceBindingSlot> listSlot( 2 );
    listSlot[0]._binding = heroID;
    listSlot[0]._object  = GameObjectHandle::make( 11, 0 );
    listSlot[1]._binding = propID;
    listSlot[1]._object  = GameObjectHandle::make( 12, 0 );
    vector<SequenceSpawnedObject> listSpawned;
    SequenceBindingView           view;
    view._pAsset       = &asset;
    view._pListSlot    = &listSlot;
    view._pListSpawned = &listSpawned;

    SW_EXPECT_TRUE( view.findHandle( heroID ) == GameObjectHandle::make( 11, 0 ) );
    SW_EXPECT_FALSE( view.findHandle( propID ).isValid() ); // 아직 스폰하지 않았다 — 씬의 칸은 보지 않는다
    unordered_map<uint32, GameObjectHandle> mapHandle;
    view.collectHandles( mapHandle ); // 한 번에 풀어도 우선순위가 같다
    SW_EXPECT_TRUE( mapHandle[heroID] == GameObjectHandle::make( 11, 0 ) );
    SW_EXPECT_FALSE( mapHandle[propID].isValid() );
    SequenceSpawnedObject spawned;
    spawned._itemIndex = 0;
    spawned._object    = GameObjectHandle::make( 40, 0 );
    listSpawned.push_back( spawned );
    SW_EXPECT_TRUE( view.findHandle( propID ) == GameObjectHandle::make( 40, 0 ) );
    view.collectHandles( mapHandle );
    SW_EXPECT_TRUE( mapHandle[propID] == GameObjectHandle::make( 40, 0 ) );
    SW_EXPECT_FALSE( view.findHandle( kSequenceNoBinding ).isValid() );
    SW_EXPECT_FALSE( view.findHandle( 99 ).isValid() );
}

/**
 * @brief [SequencerTest] 이징 칸은 저장 왕복을 지난다 — 키의 Eased 보간 · 이징 곡선, 구간 섞임 길이 · 곡선. 칸이 없는 옛 키는 기본값(이징 Linear)으로 읽힌다.
 */
SW_TEST_CASE( SequencerTest, EasingSurvivesTheSaveRoundTrip )
{
    SequenceAsset asset;
    asset._frameMax            = 60;
    asset._whenFinished        = SequenceFinishPolicy::KeepState;
    const uint32      cameraID = asset.addBinding( "Cam" );
    SequenceTrackItem cut{};
    cut._type          = SequenceItemType::CameraCut;
    cut._binding       = cameraID;
    cut._start         = 10;
    cut._end           = 40;
    cut._easeInFrames  = 6;
    cut._easeOutFrames = 3;
    cut._easeInCurve   = BlendCurve::EaseOut;
    cut._easeOutCurve  = BlendCurve::Linear;
    asset._listItem.push_back( cut );
    SequenceKeyTrack lens{};
    lens._type    = SequenceTrackType::CameraLens;
    lens._binding = cameraID;
    lens.fitChannelsToType();
    (void)lens.setChannelKey( 0, 10.0f, 0.7f );
    (void)lens.setChannelKey( 0, 40.0f, 0.3f );
    lens._listChannel[0]._listKey[0]._interpolation = CurveInterpolation::Eased;
    lens._listChannel[0]._listKey[0]._easing        = BlendCurve::SmoothStep;
    asset._listTrack.push_back( lens );

    SequenceAsset loaded;
    SW_REQUIRE_TRUE( loaded.loadFromDetachedText( asset.toXML() ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), loaded._listItem.size() );
    SW_EXPECT_EQUAL( 6, loaded._listItem[0]._easeInFrames );
    SW_EXPECT_EQUAL( 3, loaded._listItem[0]._easeOutFrames );
    SW_EXPECT_TRUE( loaded._listItem[0]._easeInCurve == BlendCurve::EaseOut );
    SW_EXPECT_TRUE( loaded._listItem[0]._easeOutCurve == BlendCurve::Linear );
    SW_REQUIRE_EQUAL( size_t( 1 ), loaded._listTrack.size() );
    const FloatCurveKey& key = loaded._listTrack[0]._listChannel[0]._listKey[0];
    SW_EXPECT_TRUE( key._interpolation == CurveInterpolation::Eased );
    SW_EXPECT_TRUE( key._easing == BlendCurve::SmoothStep );
    SW_EXPECT_NEAR( 0.5f, *loaded._listTrack[0].evaluateChannel( 0, 25.0f ), 1e-4f ); // 스무스스텝 가운데

    // 이징 칸이 생기기 전의 키(칸 없음)는 기본값으로 읽힌다 — 데이터 업그레이드가 필요 없다
    const string  oldKey = R"(<SequenceAsset _frameMin="0" _frameMax="10" _nextBindingID="2" _whenFinished="KeepState">
 <_listBinding><SequenceBinding _id="1" _name="Mover" /></_listBinding>
 <_listItem />
 <_listTrack>
  <SequenceKeyTrack _name="Move" _propertyPath="" _binding="1" _type="RigSlot">
   <_listChannel><FloatCurve><_listKey><FloatCurveKey _time="0" _value="1" _arriveTangent="0" _leaveTangent="0" _interpolation="Linear" _bAutoTangent="true" /></_listKey></FloatCurve></_listChannel>
  </SequenceKeyTrack>
 </_listTrack>
</SequenceAsset>)";
    SequenceAsset oldAsset;
    SW_REQUIRE_TRUE( oldAsset.loadFromDetachedText( oldKey ) );
    SW_EXPECT_TRUE( oldAsset._listTrack[0]._listChannel[0]._listKey[0]._easing == BlendCurve::Linear );
}

SW_TEST_FILE_END()

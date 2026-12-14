// LedgerTypesTest — 원장 공유 타입의 순수 규칙: 글자 규칙(자산 id · 사유 · 에스크로 도메인 · 토큰 · 분개 키)의 경계, 보유자 키 · 같음 · 유효성,
// 보유자 · 다리의 와이어 왕복과 깨진 몸 거절, 분개 키 만들기(멱등 키 · 바깥 토큰)와 그 결과가 원장이 받는 키인지. 원장 적용 자체는 원장 서버 쪽이 본다.
#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Serialization/Layout/LayoutSerializer.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTypes.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLedgerTypes )

using namespace sw;

namespace
{
    struct LedgerTypesTestUtil
    {
        static sw::string repeat( int32 count, utf8 ch ) { return sw::string( static_cast<size_t>( count ), ch ); }

        static BitReader makeReader( const BitWriter& writer ) { return BitReader( writer.getBytes().data(), writer.getByteCount() ); }

        /** @brief @p holder 를 쓰고 다시 읽은 결과입니다. 읽기가 거절하면 비어 있습니다. */
        static optional<LedgerHolder> roundTrip( const LedgerHolder& holder )
        {
            BitWriter writer;
            LedgerHolder::write( writer, holder );
            BitReader    reader = makeReader( writer );
            LedgerHolder read;
            if ( LedgerHolder::read( reader, read ) == false )
                return nullopt;
            return read;
        }
    };
    using Util = LedgerTypesTestUtil;
} // namespace

/** @brief [LedgerTypesTest] 글자 규칙은 소문자 · 숫자와 규칙마다 허락한 기호만, 길이 1..상한이다 */
SW_TEST_CASE( LedgerTypesTest, TextRulesAcceptOnlyTheirAlphabetAndLength )
{
    // 틀리면: 대문자 · 남의 기호 · 빈 글 · 상한+1 을 받으면 해당 거짓 단언이, 상한 정확히를 거절하면 참 단언이 진다.
    SW_EXPECT_TRUE( LedgerAssetID::isValid( "cur.gold" ) );
    SW_EXPECT_TRUE( LedgerAssetID::isValid( "item.sword-2_b" ) );
    SW_EXPECT_FALSE( LedgerAssetID::isValid( "Cur.gold" ) );
    SW_EXPECT_FALSE( LedgerAssetID::isValid( "" ) );
    SW_EXPECT_FALSE( LedgerAssetID::isValid( "cur gold" ) );
    SW_EXPECT_TRUE( LedgerAssetID::isValid( Util::repeat( LedgerConstant::kMaxAssetIDSize, 'a' ) ) );
    SW_EXPECT_FALSE( LedgerAssetID::isValid( Util::repeat( LedgerConstant::kMaxAssetIDSize + 1, 'a' ) ) );

    SW_EXPECT_TRUE( LedgerTransferRequest::isValidReason( "shop.buy" ) );
    SW_EXPECT_FALSE( LedgerTransferRequest::isValidReason( "shop-buy" ) ); // '-' 는 자산 · 토큰에만
    SW_EXPECT_TRUE( LedgerTransferRequest::isValidReason( Util::repeat( LedgerConstant::kMaxReasonSize, 'r' ) ) );
    SW_EXPECT_FALSE( LedgerTransferRequest::isValidReason( Util::repeat( LedgerConstant::kMaxReasonSize + 1, 'r' ) ) );

    SW_EXPECT_TRUE( LedgerHolder::isValidEscrowDomain( "mail_box" ) );
    SW_EXPECT_FALSE( LedgerHolder::isValidEscrowDomain( "mail.box" ) ); // 도메인은 '_' 만
    SW_EXPECT_FALSE( LedgerHolder::isValidEscrowDomain( Util::repeat( 17, 'd' ) ) );
    SW_EXPECT_TRUE( LedgerHolder::isValidEscrowToken( "t-1.a_b" ) );
    SW_EXPECT_FALSE( LedgerHolder::isValidEscrowToken( "t/1" ) );
    SW_EXPECT_TRUE( LedgerHolder::isValidEscrowToken( Util::repeat( 64, 't' ) ) );
    SW_EXPECT_FALSE( LedgerHolder::isValidEscrowToken( Util::repeat( 65, 't' ) ) );
}

/** @brief [LedgerTypesTest] 자산 id 값은 규칙에 맞는 글로만 생기고 글을 그대로 든다 */
SW_TEST_CASE( LedgerTypesTest, AssetIDParsesOnlyValidText )
{
    // 틀리면: `tryParse` 가 규칙 밖 글로 값을 만들면 거짓 단언이, 글을 바꿔 들면 글 비교가 진다.
    const optional<LedgerAssetID> gold = LedgerAssetID::tryParse( "cur.gold" );
    SW_REQUIRE_TRUE( gold.has_value() );
    SW_EXPECT_EQUAL( sw::string( "cur.gold" ), gold->getText() );
    SW_EXPECT_FALSE( LedgerAssetID::tryParse( "Cur.gold" ).has_value() );
    SW_EXPECT_FALSE( LedgerAssetID::tryParse( "" ).has_value() );
    SW_EXPECT_FALSE( LedgerAssetID::tryParse( Util::repeat( LedgerConstant::kMaxAssetIDSize + 1, 'a' ) ).has_value() );
}

/**
 * @brief [LedgerTypesTest] 와이어로 읽은 자산 id 는 읽기 검사가 규칙 밖 글을 거절한다 — 바른 id 와 빈 id(적지 않음)는 읽히고, 대문자 · 공백이 든 id 는 `ValidateFailed` 다
 * @details 틀린 id 는 `tryParse` 로 만들 수 없어 리플렉션 칸으로 글을 넣어 쓴다(쓰기는 검사하지 않는다 — 상대가 보낸 바이트와 같은 꼴).
 */
SW_TEST_CASE( LedgerTypesTest, WireAssetIDRefusesTextOutsideTheRule )
{
    const auto readBack = []( const LedgerAssetID& written, LedgerAssetID& outRead )
    {
        BitWriter writer;
        SW_EXPECT_TRUE( LayoutSerializer::write( written, writer ) );
        const vector<uint8> bytes = writer.getBytes();
        return LayoutSerializer::read( bytes.data(), static_cast<int32>( bytes.size() ), outRead );
    };
    // 음성 대조: 바른 id 와 빈 id 는 읽힌다
    LedgerAssetID read;
    SW_REQUIRE_TRUE( readBack( *LedgerAssetID::tryParse( "cur.gold" ), read ) == LayoutReadResult::Ok );
    SW_EXPECT_EQUAL( sw::string( "cur.gold" ), read.getText() );
    SW_EXPECT_TRUE( readBack( LedgerAssetID{}, read ) == LayoutReadResult::Ok );
    SW_EXPECT_TRUE( read.isEmpty() );

    const PropertyInfo* pText = LedgerAssetID::StaticType()->findProperty( hashed_string( "_text" ) );
    SW_REQUIRE_TRUE( pText != nullptr );
    for ( const utf8* pBad : { "Cur.gold", "cur gold", "cur/gold" } )
    {
        LedgerAssetID tampered;
        pText->setValue( &tampered, sw::string( pBad ) );
        LedgerAssetID target = *LedgerAssetID::tryParse( "cur.gem" );
        SW_EXPECT_TRUE_MSG( readBack( tampered, target ) == LayoutReadResult::ValidateFailed, pBad );
    }
}

/** @brief [LedgerTypesTest] 분개 키는 가운데 '/' 가 있어야 하고(앞뒤 '/' 는 범위나 꼬리가 빈 것) 길이 상한을 넘지 않는다 */
SW_TEST_CASE( LedgerTypesTest, JournalKeyNeedsAScopeAndATail )
{
    // 틀리면: '/' 검사 · 앞뒤 검사 · 길이 상한 중 하나를 빼면 해당 거짓 단언이 진다.
    SW_EXPECT_TRUE( LedgerJournalKey::isValid( "acct.1/abc" ) );
    SW_EXPECT_FALSE( LedgerJournalKey::isValid( "acct.1abc" ) );
    SW_EXPECT_FALSE( LedgerJournalKey::isValid( "/abc" ) );
    SW_EXPECT_FALSE( LedgerJournalKey::isValid( "abc/" ) );
    SW_EXPECT_FALSE( LedgerJournalKey::isValid( "" ) );
    sw::string longest = "s/";
    longest += Util::repeat( LedgerConstant::kMaxJournalKeySize - 2, 'k' );
    SW_EXPECT_TRUE( LedgerJournalKey::isValid( longest ) );
    longest += 'k';
    SW_EXPECT_FALSE( LedgerJournalKey::isValid( longest ) );
}

/** @brief [LedgerTypesTest] 보유자 키 — 계정은 소문자 16 진 16 자, 에스크로는 도메인.토큰, 시스템은 고정 이름이고, 원장 키 구분 글자 '/' 가 없다 */
SW_TEST_CASE( LedgerTypesTest, HolderKeysFollowTheirFormat )
{
    // 틀리면: 16 진 폭 · 대소문자 · 접두가 바뀌면 키 문장 단언이 진다(저장된 잔액 레코드를 못 찾는다). 보유자 키에 '/' 가 다시 들면 원장 키(`<보유자>/<자산>`)를 만들지 못한다.
    SW_EXPECT_EQUAL( sw::string( "acct.00000000000000ab" ), LedgerHolder::makeAccountKey( 0xAB ) );
    SW_EXPECT_EQUAL( sw::string( "acct.00000000000000ab" ), LedgerHolder::makeAccount( 0xAB ).tryMakeKey().value_or( "" ) );
    SW_EXPECT_EQUAL( sw::string( "esc.mail.tok1" ), LedgerHolder::makeEscrow( "mail", "tok1" ).tryMakeKey().value_or( "" ) );
    SW_EXPECT_EQUAL( sw::string( "sys.mint" ), LedgerHolder::makeMint().tryMakeKey().value_or( "" ) );
    SW_EXPECT_EQUAL( sw::string( "sys.sink" ), LedgerHolder::makeSink().tryMakeKey().value_or( "" ) );
    SW_EXPECT_FALSE( LedgerHolder::makeEscrow( "mail.x", "tok1" ).tryMakeKey().has_value() ); // 도메인이 구분 글자를 담으면 키를 만들지 않는다
}

/** @brief [LedgerTypesTest] 저장된 보유자 키 글은 `tryParseKey` 로 같은 보유자가 되고 다시 만든 키가 같다. 모르는 접두 · 규칙 밖 칸은 비어 있다 */
SW_TEST_CASE( LedgerTypesTest, HolderKeyParsesBackToTheSameHolder )
{
    // 틀리면: 접두 표가 만들기 · 읽기에서 갈리면 왕복 단언이, 접두만 보고 칸을 검사하지 않으면 거절 단언이 진다.
    for ( const utf8* pStoredKey : { "acct.00000000000000ab", "esc.mail.tok1", "esc.auction.lot-7.a_b", "sys.mint", "sys.sink" } )
    {
        const optional<LedgerHolder> holder = LedgerHolder::tryParseKey( pStoredKey );
        SW_REQUIRE_TRUE_MSG( holder.has_value(), pStoredKey );
        SW_EXPECT_EQUAL( sw::string( pStoredKey ), holder->tryMakeKey().value_or( "" ) );
    }
    const optional<LedgerHolder> account = LedgerHolder::tryParseKey( "acct.00000000000000ab" );
    SW_REQUIRE_TRUE( account.has_value() );
    SW_EXPECT_TRUE( *account == LedgerHolder::makeAccount( 0xAB ) );
    const optional<LedgerHolder> escrow = LedgerHolder::tryParseKey( "esc.auction.lot-7.a_b" );
    SW_REQUIRE_TRUE( escrow.has_value() );
    SW_EXPECT_TRUE( *escrow == LedgerHolder::makeEscrow( "auction", "lot-7.a_b" ) ); // 도메인은 첫 '.' 까지, 토큰은 '.' 을 담아도 끝까지다

    for ( const utf8* pBadKey :
          { "debt.00000000000000ab", "acct.0000000000000000", "acct.00000000000000AB", "acct.ab", "esc.mail", "esc.Mail.tok", "esc.mail.a/b", "sys.mint2", "acct/00000000000000ab", "" } )
    {
        SW_EXPECT_FALSE_MSG( LedgerHolder::tryParseKey( pBadKey ).has_value(), pBadKey );
    }
}

/** @brief [LedgerTypesTest] 자산 종류는 접두 표 하나로 정하고 `make` 와 `getKind` · `getName` 이 서로 역이다. 인스턴스 아이템은 정의 id 로 모인다 */
SW_TEST_CASE( LedgerTypesTest, AssetKindFollowsThePrefixTable )
{
    // 틀리면: 접두 표가 갈리거나 인스턴스 꼴 검사가 빠지면 종류 단언이, 만들기 · 읽기가 갈리면 왕복 단언이 진다.
    struct Sample
    {
        const utf8*     _pText;
        LedgerAssetKind _kind;
        const utf8*     _pName;
    };
    const Sample listSample[] = {
        { "cur.gold", LedgerAssetKind::Currency, "gold" },
        { "item.sword", LedgerAssetKind::Item, "sword" },
        { "item.sword-0000000000001234", LedgerAssetKind::ItemInstance, "sword-0000000000001234" },
        { "item.sword-0000000000000000", LedgerAssetKind::Item, "sword-0000000000000000" }, // 고유 번호 0 은 인스턴스가 아니다
        { "gold", LedgerAssetKind::Custom, "gold" },
        { "cur.", LedgerAssetKind::Custom, "cur." },
        { "xp.level", LedgerAssetKind::Custom, "xp.level" },
    };
    for ( const Sample& sample : listSample )
    {
        const optional<LedgerAssetID> assetID = LedgerAssetID::tryParse( sample._pText );
        SW_REQUIRE_TRUE_MSG( assetID.has_value(), sample._pText );
        SW_EXPECT_TRUE_MSG( assetID->getKind() == sample._kind, sample._pText );
        SW_EXPECT_EQUAL( sw::string( sample._pName ), sw::string( assetID->getName() ) );
        const optional<LedgerAssetID> made = LedgerAssetID::make( sample._kind, assetID->getName() );
        SW_REQUIRE_TRUE_MSG( made.has_value(), sample._pText );
        SW_EXPECT_TRUE( *made == *assetID );
    }
    SW_EXPECT_TRUE( LedgerAssetID{}.getKind() == LedgerAssetKind::Custom );
    SW_EXPECT_FALSE( LedgerAssetID::make( LedgerAssetKind::Currency, "" ).has_value() );
    SW_EXPECT_FALSE( LedgerAssetID::make( LedgerAssetKind::Item, "sword-0000000000001234" ).has_value() ); // 인스턴스 꼴은 아이템으로 만들지 않는다
    SW_EXPECT_FALSE( LedgerAssetID::make( LedgerAssetKind::Custom, "cur.gold" ).has_value() );          // 다른 종류로 읽히는 글

    const optional<LedgerAssetID> instance = LedgerAssetID::makeItemInstance( "sword", 0x1234 );
    SW_REQUIRE_TRUE( instance.has_value() );
    SW_EXPECT_EQUAL( sw::string( "item.sword-0000000000001234" ), instance->getText() );
    SW_EXPECT_EQUAL( sw::string( "item.sword" ), instance->getDefinitionID().getText() );
    SW_EXPECT_EQUAL( sw::string( "cur.gold" ), LedgerAssetID::tryParse( "cur.gold" )->getDefinitionID().getText() );
    SW_EXPECT_FALSE( LedgerAssetID::makeItemInstance( "sword", 0 ).has_value() );
    SW_EXPECT_FALSE( LedgerAssetID::makeItemInstance( "Sword", 1 ).has_value() );
    SW_EXPECT_FALSE( LedgerAssetID::makeItemInstance( Util::repeat( LedgerAssetID::kMaxItemDefIDSize + 1, 'd' ), 1 ).has_value() );
    SW_EXPECT_TRUE( LedgerAssetID::makeItemInstance( Util::repeat( LedgerAssetID::kMaxItemDefIDSize, 'd' ), 1 ).has_value() );
}

/** @brief [LedgerTypesTest] 유효성 · 같음은 종류가 쓰는 칸만 본다 — 계정 0, 규칙 밖 에스크로, Count 종류는 무효이다 */
SW_TEST_CASE( LedgerTypesTest, HolderValidityAndEqualityLookOnlyAtTheirKindProperties )
{
    // 틀리면: 계정 0 · 대문자 도메인 · Count 를 받으면 무효 단언이, 종류를 안 보고 비교하면 발행 ≠ 소각이, 안 쓰는 칸까지 비교하면 마지막 같음 단언이 진다.
    SW_EXPECT_TRUE( LedgerHolder::makeAccount( 1 ).isValid() );
    SW_EXPECT_FALSE( LedgerHolder::makeAccount( 0 ).isValid() );
    SW_EXPECT_FALSE( LedgerHolder::makeEscrow( "Mail", "tok" ).isValid() );
    SW_EXPECT_FALSE( LedgerHolder::makeEscrow( "mail", "" ).isValid() );
    LedgerHolder unknown;
    unknown._kind = LedgerHolderKind::Count;
    SW_EXPECT_FALSE( unknown.isValid() );

    SW_EXPECT_TRUE( LedgerHolder::makeAccount( 5 ) == LedgerHolder::makeAccount( 5 ) );
    SW_EXPECT_TRUE( LedgerHolder::makeAccount( 5 ) != LedgerHolder::makeAccount( 6 ) );
    SW_EXPECT_TRUE( LedgerHolder::makeEscrow( "mail", "a" ) != LedgerHolder::makeEscrow( "mail", "b" ) );
    SW_EXPECT_TRUE( LedgerHolder::makeMint() != LedgerHolder::makeSink() );
    SW_EXPECT_TRUE( LedgerHolder::makeMint().isSystem() );
    SW_EXPECT_FALSE( LedgerHolder::makeAccount( 1 ).isSystem() );
    LedgerHolder mintWithStray = LedgerHolder::makeMint();
    mintWithStray._accountID   = 99;
    SW_EXPECT_TRUE( mintWithStray == LedgerHolder::makeMint() );
}

/** @brief [LedgerTypesTest] 보유자는 종류마다 왕복하고, 모르는 종류 · 무효 보유자 · 잘린 몸은 읽기가 거절한다 */
SW_TEST_CASE( LedgerTypesTest, HolderWireRoundTripsAndRefusesBadBodies )
{
    // 틀리면: 종류의 칸을 빠뜨려 쓰면 왕복 같음이, 종류 상한 · 유효성 · 넘침 검사를 빼면 해당 거절 단언이 진다.
    const LedgerHolder listHolder[] = { LedgerHolder::makeAccount( 0x1234567890ull ), LedgerHolder::makeEscrow( "auction", "lot-7" ), LedgerHolder::makeMint(),
                                        LedgerHolder::makeSink() };
    for ( const LedgerHolder& holder : listHolder )
    {
        const optional<LedgerHolder> read = Util::roundTrip( holder );
        SW_REQUIRE_TRUE( read.has_value() );
        SW_EXPECT_TRUE( *read == holder );
    }
    {
        BitWriter writer;
        writer.writeVarUint( static_cast<uint64>( LedgerHolderKind::Count ) );
        BitReader    reader = Util::makeReader( writer );
        LedgerHolder read;
        SW_EXPECT_FALSE( LedgerHolder::read( reader, read ) );
    }
    SW_EXPECT_FALSE( Util::roundTrip( LedgerHolder::makeAccount( 0 ) ).has_value() );
    SW_EXPECT_FALSE( Util::roundTrip( LedgerHolder::makeEscrow( "Bad", "tok" ) ).has_value() );
    {
        BitWriter writer;
        LedgerHolder::write( writer, LedgerHolder::makeEscrow( "auction", "lot-7" ) );
        BitReader    reader( writer.getBytes().data(), 2 ); // 종류와 도메인 길이만 남긴다
        LedgerHolder read;
        SW_EXPECT_FALSE( LedgerHolder::read( reader, read ) );
    }
}

/** @brief [LedgerTypesTest] 다리는 왕복하고, 자산 id 가 상한을 넘거나 규칙 밖이면 읽기가 거절한다(바른 id 는 읽힌다) */
SW_TEST_CASE( LedgerTypesTest, PostingWireRoundTripsAndCapsTheAssetID )
{
    // 틀리면: 금액 부호 · 자산 칸이 왕복에서 바뀌면 같음 단언이, 자산 상한 · 규칙을 읽기에서 보지 않으면 거절 단언이 진다.
    LedgerPosting posting;
    posting._from    = LedgerHolder::makeAccount( 7 );
    posting._to      = LedgerHolder::makeEscrow( "mail", "m1" );
    posting._assetID = *LedgerAssetID::tryParse( "cur.gold" );
    posting._amount  = -25; // 음수도 그대로 싣는다(금액 규칙은 원장이 본다)
    {
        BitWriter writer;
        LedgerPosting::write( writer, posting );
        BitReader     reader = Util::makeReader( writer );
        LedgerPosting read;
        SW_REQUIRE_TRUE( LedgerPosting::read( reader, read ) );
        SW_EXPECT_TRUE( read._from == posting._from );
        SW_EXPECT_TRUE( read._to == posting._to );
        SW_EXPECT_TRUE( posting._assetID == read._assetID );
        SW_EXPECT_EQUAL( posting._amount, read._amount );
    }
    // 틀린 id 는 `tryParse` 로 만들 수 없어 리플렉션 칸으로 글을 넣어 쓴다(보낸 쪽이 손댄 바이트와 같은 꼴)
    const PropertyInfo* pText = LedgerAssetID::StaticType()->findProperty( hashed_string( "_text" ) );
    SW_REQUIRE_TRUE( pText != nullptr );
    for ( const sw::string& bad : { Util::repeat( LedgerConstant::kMaxAssetIDSize + 1, 'a' ), sw::string( "Cur.gold" ), sw::string() } )
    {
        pText->setValue( &posting._assetID, bad );
        BitWriter writer;
        LedgerPosting::write( writer, posting );
        BitReader     reader = Util::makeReader( writer );
        LedgerPosting read;
        SW_EXPECT_FALSE_MSG( LedgerPosting::read( reader, read ), bad.c_str() );
    }
}

/** @brief [LedgerTypesTest] 분개 키 만들기 — 멱등 키는 범위/16 진 32 자, 토큰은 범위/토큰 바이트의 16 진이고 범위 · 빈 토큰은 거절한다 */
SW_TEST_CASE( LedgerTypesTest, JournalKeysFromIdempotencyAndTokens )
{
    // 틀리면: 16 진 순서(높은 쪽 먼저) · 바이트 펴기가 바뀌면 문장 단언이, 범위 · 빈 토큰 검사를 빼면 거절 단언이, 실패 때 글을 남기면 빈 글 단언이 진다.
    SW_EXPECT_EQUAL( sw::string( "acct.0000000000000001/00000000000000020000000000000003" ),
                     LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( 1 ), 2, 3 ) );
    SW_EXPECT_EQUAL( sw::string( "gm.00000000000000ff" ), LedgerJournalKey::makeAdminScope( 0xFF ) );

    sw::string key;
    SW_REQUIRE_TRUE( LedgerJournalKey::makeFromToken( "mail.claim", "ab", key ) );
    SW_EXPECT_EQUAL( sw::string( "mail.claim/6162" ), key );
    SW_EXPECT_TRUE( LedgerJournalKey::isValid( key ) );

    SW_EXPECT_FALSE( LedgerJournalKey::makeFromToken( "Mail", "ab", key ) );
    SW_EXPECT_TRUE( key.empty() );
    SW_EXPECT_FALSE( LedgerJournalKey::makeFromToken( "mail", "", key ) );
    SW_EXPECT_FALSE( LedgerJournalKey::makeFromToken( "mail", Util::repeat( LedgerConstant::kMaxTokenBytes + 1, 'x' ), key ) );
}

/**
 * @brief [LedgerTypesTest] 토큰으로 만든 분개 키는 언제나 원장이 받는 키다 — 만들 수 있다고 하고 원장이 Invalid 로 거절하는 키를 내지 않는다.
 * @details 토큰 상한은 분개 키 상한에서 낸다(범위 상한 + '/' + 16 진). 예전 상한(96 바이트, 16 진 192 자)은 긴 범위와 합치면 키 상한(200)을 넘어,
 *          와이어가 받은 청약철회 거래 id 가 원장 앞에서 거절됐다. 범위가 상한을 넘으면 만들기가 거절한다.
 */
SW_TEST_CASE( LedgerTypesTest, TokenJournalKeyIsAlwaysAValidJournalKey )
{
    // 틀리면: 토큰 상한이 키 상한과 갈리면 상한 범위 + 상한 토큰이 거절되거나 원장이 받지 않는 키라 REQUIRE · 유효 단언이, 범위 상한 검사를 빼면 거짓 단언이 진다.
    const sw::string longestScope = Util::repeat( LedgerConstant::kMaxJournalScopeSize, 's' );
    const sw::string longestToken = Util::repeat( LedgerConstant::kMaxTokenBytes, 'x' );
    sw::string       key;
    SW_REQUIRE_TRUE( LedgerJournalKey::makeFromToken( longestScope, longestToken, key ) );
    SW_EXPECT_TRUE( LedgerJournalKey::isValid( key ) );
    SW_EXPECT_FALSE( LedgerJournalKey::makeFromToken( Util::repeat( LedgerConstant::kMaxJournalScopeSize + 1, 's' ), "ab", key ) );
    SW_EXPECT_TRUE( key.empty() );
}

SW_TEST_FILE_END()

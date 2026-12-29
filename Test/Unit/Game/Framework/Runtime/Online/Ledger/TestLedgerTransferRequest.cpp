// LedgerTransferRequestTest — 원장 공유 타입의 순수 규칙: 글자 규칙(자산 id · 사유 · 에스크로 도메인 · 토큰 · 분개 키)의 경계, 보유자 키 · 같음 · 유효성,
// 다리 바이트(분개 내용 해시의 재료)가 칸마다 달라지는지, 분개 키 만들기(멱등 키 · 바깥 토큰)와 그 결과가 원장이 받는 키인지. 원장 적용 자체는 원장 서버 쪽이 본다.
#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"

SW_TEST_FILE_BEGIN( TestLedgerTransferRequest )

using namespace sw;

namespace
{
    struct LedgerTransferRequestTestUtil
    {
        static sw::string repeat( int32 count, utf8 ch ) { return sw::string( static_cast<size_t>( count ), ch ); }

        /** @brief 원장이 내용 해시에 넣는 @p posting 의 바이트입니다(`LedgerStore` 의 `computeContentHash`). */
        static vector<uint8> makeBytes( const LedgerPosting& posting )
        {
            BitWriter writer;
            LedgerPosting::write( writer, posting );
            return writer.getBytes();
        }
    };
    using Util = LedgerTransferRequestTestUtil;
} // namespace

/** @brief [LedgerTransferRequestTest] 글자 규칙은 소문자 · 숫자와 규칙마다 허락한 기호만, 길이 1..상한이다 */
SW_TEST_CASE( LedgerTransferRequestTest, TextRulesAcceptOnlyTheirAlphabetAndLength )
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

/** @brief [LedgerTransferRequestTest] 자산 id 값은 규칙에 맞는 글로만 생기고 글을 그대로 든다 */
SW_TEST_CASE( LedgerTransferRequestTest, AssetIDParsesOnlyValidText )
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
 * @brief [LedgerTransferRequestTest] 와이어로 읽은 자산 id 는 읽기 검사가 규칙 밖 글을 거절한다 — 바른 id 와 빈 id(적지 않음)는 읽히고, 대문자 · 공백이 든 id 는 `ValidateFailed` 다
 * @details 틀린 id 는 `tryParse` 로 만들 수 없어 리플렉션 칸으로 글을 넣어 쓴다(쓰기는 검사하지 않는다 — 상대가 보낸 바이트와 같은 꼴).
 */
SW_TEST_CASE( LedgerTransferRequestTest, WireAssetIDRefusesTextOutsideTheRule )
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

/** @brief [LedgerTransferRequestTest] 분개 키는 가운데 '/' 가 있어야 하고(앞뒤 '/' 는 범위나 꼬리가 빈 것) 길이 상한을 넘지 않는다 */
SW_TEST_CASE( LedgerTransferRequestTest, JournalKeyNeedsAScopeAndATail )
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

/** @brief [LedgerTransferRequestTest] 보유자 키 — 계정은 소문자 16 진 16 자, 에스크로는 도메인.토큰, 시스템은 고정 이름이고, 원장 키 구분 글자 '/' 가 없다 */
SW_TEST_CASE( LedgerTransferRequestTest, HolderKeysFollowTheirFormat )
{
    // 틀리면: 16 진 폭 · 대소문자 · 접두가 바뀌면 키 문장 단언이 진다(저장된 잔액 레코드를 못 찾는다). 보유자 키에 '/' 가 다시 들면 원장 키(`<보유자>/<자산>`)를 만들지 못한다.
    SW_EXPECT_EQUAL( sw::string( "acct.00000000000000ab" ), LedgerHolder::makeAccountKey( 0xAB ) );
    SW_EXPECT_EQUAL( sw::string( "acct.00000000000000ab" ), LedgerHolder::makeAccount( 0xAB ).tryMakeKey().value_or( "" ) );
    SW_EXPECT_EQUAL( sw::string( "esc.mail.tok1" ), LedgerHolder::makeEscrow( "mail", "tok1" ).tryMakeKey().value_or( "" ) );
    SW_EXPECT_EQUAL( sw::string( "sys.mint" ), LedgerHolder::makeMint().tryMakeKey().value_or( "" ) );
    SW_EXPECT_EQUAL( sw::string( "sys.sink" ), LedgerHolder::makeSink().tryMakeKey().value_or( "" ) );
    SW_EXPECT_FALSE( LedgerHolder::makeEscrow( "mail.x", "tok1" ).tryMakeKey().has_value() ); // 도메인이 구분 글자를 담으면 키를 만들지 않는다
}

/** @brief [LedgerTransferRequestTest] 저장된 보유자 키 글은 `tryParseKey` 로 같은 보유자가 되고 다시 만든 키가 같다. 모르는 접두 · 규칙 밖 칸은 비어 있다 */
SW_TEST_CASE( LedgerTransferRequestTest, HolderKeyParsesBackToTheSameHolder )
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

/** @brief [LedgerTransferRequestTest] 자산 종류는 접두 표 하나로 정하고 `make` 와 `getType` · `getName` 이 서로 역이다. 인스턴스 아이템은 정의 id 로 모인다 */
SW_TEST_CASE( LedgerTransferRequestTest, AssetTypeFollowsThePrefixTable )
{
    // 틀리면: 접두 표가 갈리거나 인스턴스 꼴 검사가 빠지면 종류 단언이, 만들기 · 읽기가 갈리면 왕복 단언이 진다.
    struct Sample
    {
        const utf8*     _pText;
        LedgerAssetType _type;
        const utf8*     _pName;
    };
    const Sample arrListSample[] = {
        { "cur.gold", LedgerAssetType::Currency, "gold" },
        { "item.sword", LedgerAssetType::Item, "sword" },
        { "item.sword-0000000000001234", LedgerAssetType::ItemInstance, "sword-0000000000001234" },
        { "item.sword-0000000000000000", LedgerAssetType::Item, "sword-0000000000000000" }, // 고유 번호 0 은 인스턴스가 아니다
        { "gold", LedgerAssetType::Custom, "gold" },
        { "cur.", LedgerAssetType::Custom, "cur." },
        { "xp.level", LedgerAssetType::Custom, "xp.level" },
    };
    for ( const Sample& sample : arrListSample )
    {
        const optional<LedgerAssetID> assetID = LedgerAssetID::tryParse( sample._pText );
        SW_REQUIRE_TRUE_MSG( assetID.has_value(), sample._pText );
        SW_EXPECT_TRUE_MSG( assetID->getType() == sample._type, sample._pText );
        SW_EXPECT_EQUAL( sw::string( sample._pName ), sw::string( assetID->getName() ) );
        const optional<LedgerAssetID> made = LedgerAssetID::make( sample._type, assetID->getName() );
        SW_REQUIRE_TRUE_MSG( made.has_value(), sample._pText );
        SW_EXPECT_TRUE( *made == *assetID );
    }
    SW_EXPECT_TRUE( LedgerAssetID{}.getType() == LedgerAssetType::Custom );
    SW_EXPECT_FALSE( LedgerAssetID::make( LedgerAssetType::Currency, "" ).has_value() );
    SW_EXPECT_FALSE( LedgerAssetID::make( LedgerAssetType::Item, "sword-0000000000001234" ).has_value() ); // 인스턴스 꼴은 아이템으로 만들지 않는다
    SW_EXPECT_FALSE( LedgerAssetID::make( LedgerAssetType::Custom, "cur.gold" ).has_value() );          // 다른 종류로 읽히는 글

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

/** @brief [LedgerTransferRequestTest] 이동 수량 규칙 — 빈 id 는 거절, 인스턴스 아이템은 1 만, 그 밖은 1..상한이다 */
SW_TEST_CASE( LedgerTransferRequestTest, AssetAmountFollowsTheAssetType )
{
    SW_EXPECT_FALSE( LedgerAssetID{}.isValidAmount( 1 ) );

    const optional<LedgerAssetID> instance = LedgerAssetID::makeItemInstance( "sword", 0x1234 );
    SW_REQUIRE_TRUE( instance.has_value() );
    SW_EXPECT_TRUE( instance->isValidAmount( 1 ) );
    SW_EXPECT_FALSE( instance->isValidAmount( 2 ) );
    SW_EXPECT_FALSE( instance->isValidAmount( 0 ) );

    const optional<LedgerAssetID> gold = LedgerAssetID::tryParse( "cur.gold" );
    SW_REQUIRE_TRUE( gold.has_value() );
    SW_EXPECT_FALSE( gold->isValidAmount( 0 ) );
    SW_EXPECT_FALSE( gold->isValidAmount( -1 ) );
    SW_EXPECT_TRUE( gold->isValidAmount( 1 ) );
    SW_EXPECT_TRUE( gold->isValidAmount( LedgerConstant::kMaxAmount ) );
    SW_EXPECT_FALSE( gold->isValidAmount( LedgerConstant::kMaxAmount + 1 ) );
}

/** @brief [LedgerTransferRequestTest] 유효성 · 같음은 종류가 쓰는 칸만 본다 — 계정 0, 규칙 밖 에스크로, Count 종류는 무효이다 */
SW_TEST_CASE( LedgerTransferRequestTest, HolderValidityAndEqualityLookOnlyAtTheirTypeProperties )
{
    // 틀리면: 계정 0 · 대문자 도메인 · Count 를 받으면 무효 단언이, 종류를 안 보고 비교하면 발행 ≠ 소각이, 안 쓰는 칸까지 비교하면 마지막 같음 단언이 진다.
    SW_EXPECT_TRUE( LedgerHolder::makeAccount( 1 ).isValid() );
    SW_EXPECT_FALSE( LedgerHolder::makeAccount( 0 ).isValid() );
    SW_EXPECT_FALSE( LedgerHolder::makeEscrow( "Mail", "tok" ).isValid() );
    SW_EXPECT_FALSE( LedgerHolder::makeEscrow( "mail", "" ).isValid() );
    LedgerHolder unknown;
    unknown._type = LedgerHolderType::Count;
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

/** @brief [LedgerTransferRequestTest] 다리 바이트(분개 내용 해시의 재료)는 같은 다리에서 같고, 보유자 · 자산 · 금액의 칸이 하나만 달라도 달라진다 */
SW_TEST_CASE( LedgerTransferRequestTest, PostingBytesChangeWithEveryField )
{
    // 틀리면: 쓰기가 칸 하나(보유자 종류 · 계정 id · 에스크로 도메인 · 토큰 · 자산 · 금액 부호)를 빠뜨리면 다른 요청이 같은 멱등 내용으로 읽혀 그 줄의 단언이 진다.
    LedgerPosting base;
    base._from    = LedgerHolder::makeAccount( 7 );
    base._to      = LedgerHolder::makeEscrow( "mail", "m1" );
    base._assetID = *LedgerAssetID::tryParse( "cur.gold" );
    base._amount  = 25;
    const vector<uint8> baseBytes = Util::makeBytes( base );
    SW_EXPECT_TRUE( Util::makeBytes( base ) == baseBytes );

    LedgerPosting otherType = base;
    otherType._from         = LedgerHolder::makeMint();
    LedgerPosting otherAccount = base;
    otherAccount._from         = LedgerHolder::makeAccount( 8 );
    LedgerPosting otherDomain = base;
    otherDomain._to           = LedgerHolder::makeEscrow( "auction", "m1" );
    LedgerPosting otherToken = base;
    otherToken._to           = LedgerHolder::makeEscrow( "mail", "m2" );
    LedgerPosting otherAsset = base;
    otherAsset._assetID      = *LedgerAssetID::tryParse( "cur.gem" );
    LedgerPosting negated = base;
    negated._amount       = -25;
    SW_EXPECT_FALSE( Util::makeBytes( otherType ) == baseBytes );
    SW_EXPECT_FALSE( Util::makeBytes( otherAccount ) == baseBytes );
    SW_EXPECT_FALSE( Util::makeBytes( otherDomain ) == baseBytes );
    SW_EXPECT_FALSE( Util::makeBytes( otherToken ) == baseBytes );
    SW_EXPECT_FALSE( Util::makeBytes( otherAsset ) == baseBytes );
    SW_EXPECT_FALSE( Util::makeBytes( negated ) == baseBytes );
}

/** @brief [LedgerTransferRequestTest] 분개 키 만들기 — 멱등 키는 범위/16 진 32 자, 토큰은 범위/토큰 바이트의 16 진이고 범위 · 빈 토큰은 거절한다 */
SW_TEST_CASE( LedgerTransferRequestTest, JournalKeysFromIdempotencyAndTokens )
{
    // 틀리면: 16 진 순서(높은 쪽 먼저) · 바이트 펴기가 바뀌면 문장 단언이, 범위 · 빈 토큰 검사를 빼면 거절 단언이, 실패 때 글을 남기면 빈 글 단언이 진다.
    SW_EXPECT_EQUAL( sw::string( "acct.0000000000000001/00000000000000020000000000000003" ),
                     LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( 1 ), 2, 3 ) );
    SW_EXPECT_EQUAL( sw::string( "gm.00000000000000ff" ), LedgerJournalKey::makeAdminScope( 0xFF ) );

    sw::string key;
    SW_REQUIRE_TRUE( LedgerJournalKey::tryMakeFromToken( "mail.claim", "ab", key ) );
    SW_EXPECT_EQUAL( sw::string( "mail.claim/6162" ), key );
    SW_EXPECT_TRUE( LedgerJournalKey::isValid( key ) );

    SW_EXPECT_FALSE( LedgerJournalKey::tryMakeFromToken( "Mail", "ab", key ) );
    SW_EXPECT_TRUE( key.empty() );
    SW_EXPECT_FALSE( LedgerJournalKey::tryMakeFromToken( "mail", "", key ) );
    SW_EXPECT_FALSE( LedgerJournalKey::tryMakeFromToken( "mail", Util::repeat( LedgerConstant::kMaxTokenBytes + 1, 'x' ), key ) );
}

/**
 * @brief [LedgerTransferRequestTest] 토큰으로 만든 분개 키는 언제나 원장이 받는 키다 — 만들 수 있다고 하고 원장이 Invalid 로 거절하는 키를 내지 않는다.
 * @details 토큰 상한은 분개 키 상한에서 낸다(범위 상한 + '/' + 16 진). 예전 상한(96 바이트, 16 진 192 자)은 긴 범위와 합치면 키 상한(200)을 넘어,
 *          와이어가 받은 청약철회 거래 id 가 원장 앞에서 거절됐다. 범위가 상한을 넘으면 만들기가 거절한다.
 */
SW_TEST_CASE( LedgerTransferRequestTest, TokenJournalKeyIsAlwaysAValidJournalKey )
{
    // 틀리면: 토큰 상한이 키 상한과 갈리면 상한 범위 + 상한 토큰이 거절되거나 원장이 받지 않는 키라 REQUIRE · 유효 단언이, 범위 상한 검사를 빼면 거짓 단언이 진다.
    const sw::string longestScope = Util::repeat( LedgerConstant::kMaxJournalScopeSize, 's' );
    const sw::string longestToken = Util::repeat( LedgerConstant::kMaxTokenBytes, 'x' );
    sw::string       key;
    SW_REQUIRE_TRUE( LedgerJournalKey::tryMakeFromToken( longestScope, longestToken, key ) );
    SW_EXPECT_TRUE( LedgerJournalKey::isValid( key ) );
    SW_EXPECT_FALSE( LedgerJournalKey::tryMakeFromToken( Util::repeat( LedgerConstant::kMaxJournalScopeSize + 1, 's' ), "ab", key ) );
    SW_EXPECT_TRUE( key.empty() );
}

/** @brief [LedgerTransferRequestTest] 장비 발행 다리는 한 개마다 새 개체 다리가 되고 상태가 함께 실린다. 난수가 없거나(0) 다리가 상한을 넘으면 거절하고 요청은 그대로다 */
SW_TEST_CASE( LedgerTransferRequestTest, IssueInstancesSplitsEquipmentPostings )
{
    // 틀리면: seed 0 을 받으면 모든 발행이 같은 id 를 내고, 상한을 안 보면 원장이 커밋에서 거절해 우편이 영영 남는다.
    const ILedgerPolicy& policy = test::OpenLedgerPolicy::get();
    const auto           make   = [&policy]( int64 amount )
    {
        LedgerTransferRequest request{ policy };
        request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( 7 ), LedgerAssetID::parseOrEmpty( test::OpenLedgerPolicy::kInstanceOnlyAsset ), amount );
        request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( 7 ), LedgerAssetID::parseOrEmpty( "cur.gold" ), 5 );
        return request;
    };
    LedgerTransferRequest request = make( 2 );
    SW_EXPECT_FALSE( request.issueInstances( policy, 0 ) );
    SW_EXPECT_EQUAL( size_t( 2 ), request._listPosting.size() );
    SW_EXPECT_TRUE( request._listMintItem.empty() );

    SW_REQUIRE_TRUE( request.issueInstances( policy, 9 ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), request._listPosting.size() );
    SW_REQUIRE_EQUAL( size_t( 2 ), request._listMintItem.size() );
    for ( size_t index = 0; index < 2; ++index )
    {
        SW_EXPECT_TRUE( request._listPosting[index]._assetID == request._listMintItem[index]._assetID );
        SW_EXPECT_TRUE( request._listPosting[index]._assetID.getType() == LedgerAssetType::ItemInstance );
        SW_EXPECT_EQUAL( int64( 1 ), request._listPosting[index]._amount );
    }
    SW_EXPECT_TRUE( request._listMintItem[0]._assetID != request._listMintItem[1]._assetID );
    LedgerTransferRequest again = make( 2 );
    SW_REQUIRE_TRUE( again.issueInstances( policy, 9 ) );
    SW_EXPECT_TRUE( again._listMintItem[0]._assetID == request._listMintItem[0]._assetID ); // 충돌 재시도가 같은 개체를 짠다

    LedgerTransferRequest full = make( LedgerConstant::kMaxPostingCount - 1 );
    SW_EXPECT_TRUE( full.issueInstances( policy, 9 ) );
    LedgerTransferRequest over = make( LedgerConstant::kMaxPostingCount );
    SW_EXPECT_FALSE( over.issueInstances( policy, 9 ) );
    SW_EXPECT_EQUAL( size_t( 2 ), over._listPosting.size() );

    LedgerTransferRequest goldOnly{ policy };
    goldOnly.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( 7 ), LedgerAssetID::parseOrEmpty( "cur.gold" ), 5 );
    SW_EXPECT_TRUE( goldOnly.issueInstances( policy, 0 ) ); // 발행할 장비가 없으면 난수를 묻지 않는다
}

/** @brief [LedgerTransferRequestTest] 발행 다리 수는 장비 한 개가 한 다리이고, 수량이 아무리 커도 상한 + 1 에서 멈춘다. 상태 비교는 칸 하나만 달라도 다르다 */
SW_TEST_CASE( LedgerTransferRequestTest, IssuePostingCountIsClamped )
{
    // 틀리면: 수량을 그대로 더하면 int64 상한 근처의 위조 첨부가 넘쳐 작은 수로 돌아온다.
    const ILedgerPolicy&            policy    = test::OpenLedgerPolicy::get();
    const LedgerAssetID             equipment = LedgerAssetID::parseOrEmpty( test::OpenLedgerPolicy::kInstanceOnlyAsset );
    const LedgerAssetAmount         gold{ LedgerAssetID::parseOrEmpty( "cur.gold" ), 500 };
    const vector<LedgerAssetAmount> listSmall{ gold, LedgerAssetAmount{ equipment, 3 } };
    SW_EXPECT_EQUAL( 4, LedgerTransferRequest::computeIssuePostingCount( policy, listSmall ) );
    const LedgerAssetAmount         huge{ equipment, LedgerConstant::kMaxAmount };
    const vector<LedgerAssetAmount> listHuge{ huge, huge, gold };
    SW_EXPECT_EQUAL( LedgerConstant::kMaxPostingCount + 1, LedgerTransferRequest::computeIssuePostingCount( policy, listHuge ) );

    LedgerItemState left;
    left._durability      = 10.0f;
    LedgerItemState right = left;
    SW_EXPECT_TRUE( LedgerItemState::isSame( left, right ) );
    right._durability = 9.5f;
    SW_EXPECT_FALSE( LedgerItemState::isSame( left, right ) );
}

SW_TEST_FILE_END()

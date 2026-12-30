/**
 * @file LedgerTransferRequest.h
 * @brief 원장이 쓰는 타입을 정의합니다.
 * @details 보유자(계정, 에스크로, 발행, 소각), 이동 레그(leg), 잔액, 요청, 결과, 분개를 정의하고, 분개 키를 만드는 방법과 글자 규칙도 여기서 정한다.
 *          원장은 자산의 뜻을 모른다. 자산 id 는 `[0-9a-z_.-]` 48 자 이하이고, 종류(`LedgerAssetType`)는 `LedgerAssetID::getType` 가 접두 표 하나로 정한다. 뜻은 카탈로그가 준다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BitWriter;
    class ValidationContext;

    /** @brief 원장 보유자의 종류입니다. 와이어와 저장에 쓰는 값이라 순서를 바꾸면 안 됩니다(저장 레코드는 열거자 이름으로 싣는다). */
    ENUM()
    enum class LedgerHolderType : uint8
    {
        Account = 0, ///< 플레이어 계정. 잔액이 음수가 되지 않는다(환불 회수 `_bAllowDebt` 만 예외로 빚을 허용한다)
        Escrow,      ///< 에스크로(경매, 우편 첨부). 음수가 되지 않는다. 도메인과 토큰으로 이름을 정한다
        Mint,        ///< 발행. 잔액 레코드가 없다(분개의 합이 발행량)
        Sink,        ///< 소각. 잔액 레코드가 없다
        Count,
    };

    /**
     * @brief 원장 자산의 종류입니다. 자산 id 글의 접두로 정하며 접두 표는 `LedgerTransferRequest.cpp` 에 하나 있습니다(언리얼 `FPrimaryAssetId` 의 `Type:Name` 에서 Type 자리).
     * @details 접두는 저장된 id 의 글 꼴이라 바꾸지 않는다. 설정(거래 허용 종류)은 열거자 이름으로 싣는다.
     */
    ENUM()
    enum class LedgerAssetType : uint8
    {
        Currency = 0, ///< `cur.<이름>`. 지갑 화폐
        Item,         ///< `item.<이름>`. 개수로 쌓이는 아이템
        ItemInstance, ///< `item.<정의>-<16 진 16>`. 한 개마다 상태가 있는 아이템. 수량은 1 이다(`LedgerAssetID::isValidAmount`)
        Custom,       ///< 위 꼴이 아닌 게임 고유 자산. 지갑 · 인벤토리에 비추지 않는다. `getType` 가 앞 종류부터 맞춰 보므로 끝에 둔다
        Count,
    };

    /** @brief 원장 보유자 하나입니다. 키는 `acct.<16 진 16>`, `esc.<도메인>.<토큰>`, `sys.mint`, `sys.sink` 중 하나이고, `tryMakeKey` 와 `tryParseKey` 가 같은 접두 표를 씁니다. 원장 키의 앞 칸이라 '/' 가 없다. */
    REFLECT()
    struct SW_GAME_API LedgerHolder
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LedgerConstant::kMaxStoredTextSize )
        string _escrowDomain{}; ///< Escrow 만 쓴다. `[0-9a-z_]`, 16 자 이하("mail", "auction")
        PROPERTY( MaxCount = LedgerConstant::kMaxStoredTextSize )
        string _escrowToken{}; ///< Escrow 만 쓴다. `[0-9a-z_.-]`, 64 자 이하
        PROPERTY()
        uint64 _accountID{ 0 }; ///< Account 만
        PROPERTY()
        LedgerHolderType _type{ LedgerHolderType::Mint };

        static LedgerHolder makeAccount( uint64 accountID );
        static LedgerHolder makeEscrow( string_view domain, string_view token );
        static LedgerHolder makeMint();
        static LedgerHolder makeSink();

        /** @brief 잔액 레코드를 두지 않는 종류(발행 · 소각)면 true 입니다. 모르는 종류는 false. */
        bool isSystem() const;
        /** @brief 잔액이 음수여도 위반이 아니라 빚으로 세는 종류면 true 입니다(계정). */
        bool allowsDebt() const;
        /** @brief 계정 id 가 0 이거나, 도메인이나 토큰이 규칙 밖이거나, 모르는 종류면 false 입니다. */
        bool isValid() const;
        /**
         * @brief 보유자 키입니다. 모르는 종류이거나 맡김 도메인이 규칙 밖이면 없음입니다.
         * @details 빈 글로 실패를 알리면 그 글이 원장 키(`<보유자 키>/<자산>`)의 앞 칸으로 들어가 `/gold` 같은 키가 모양 검사를 지난다. 그래서 없음으로 돌려준다.
         */
        [[nodiscard]] optional<string> tryMakeKey() const;
        /** @brief 계정 @p accountID 의 보유자 키입니다(늘 만들어진다). */
        [[nodiscard]] static string makeAccountKey( uint64 accountID );
        /** @brief `tryMakeKey` 의 역입니다. 접두가 표에 없거나 칸이 규칙 밖이면(`isValid` 가 false) 비어 있습니다. */
        [[nodiscard]] static optional<LedgerHolder> tryParseKey( string_view key );
        /** @brief 에스크로 도메인 규칙(`[0-9a-z_]`, 1..16)에 맞으면 true 입니다. */
        [[nodiscard]] static bool isValidEscrowDomain( string_view domain );
        /** @brief 에스크로 토큰 규칙(`[0-9a-z_.-]`, 1..64)에 맞으면 true 입니다. 우편 멱등 키도 이 규칙이다. */
        [[nodiscard]] static bool isValidEscrowToken( string_view token );
        bool                      operator==( const LedgerHolder& other ) const;
        bool                      operator!=( const LedgerHolder& other ) const { return ( *this == other ) == false; }

        /** @brief 분개 내용 해시(`LedgerStore` 의 멱등 비교)의 재료를 씁니다. 저장된 해시와 맞아야 하므로 꼴을 바꾸지 않는다. 읽는 쪽은 없다. */
        static void write( BitWriter& outWriter, const LedgerHolder& holder );
    };

    /**
     * @class LedgerAssetID
     * @brief 원장 글자 규칙(`[0-9a-z_.-]`, 1..`LedgerConstant::kMaxAssetIDSize`)을 지난 자산 id 이거나 빈 id 입니다. 규칙 밖 글로는 만들 수 없습니다(`tryParse`).
     * @details 언리얼 `FUniqueNetIdRepl` · 유니티 Services `PlayerId` 처럼 식별자를 검증된 값 형식으로 둔다. 원장 잔액 질의(`LedgerStore::readBalance` · `listBalancePage`)와
     *          이동 다리(`LedgerPosting`) · 거래 항목(`LedgerAssetAmount`) · 와이어 요청 칸(`GuildAssetRequest` · `GuildWithdrawalGrantRequest` · `AdminRequest`)이 이 형식이라,
     *          글을 넘기는 쪽이 검사를 빼먹으면 컴파일에서 멈춘다. 상점 카탈로그(가격 · 지급은 `LedgerAssetAmount`, 재원 목록)와 영수증 줄도 이 형식이다.
     *          와이어 · 저장소 읽기는 읽기 검사(`validateRead`)가 규칙 밖 글을 거절한다 — 스키마 결합형 읽기(`LayoutSerializer::read`)와 이진 · 글 읽기 공통 끝이
     *          그 검사를 부른다(`PropertyConstraints::isReadAccepted`). 빈 id 는 "적지 않음" 이다(명령마다 쓰는 칸만 채우는 요청) — 원장 · 자산이 필요한 처리기는 빈 id 를 거절한다.
     *          우편 첨부(`LedgerAssetAmount`)도 이 형식이다. 잔액(`LedgerBalance`) · 길드 창고 · 거래 잔액 · 리더보드 보상 · 감사 보고서 · 분개 레코드도 이 형식이다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API LedgerAssetID
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kMaxItemDefIDSize = 24; ///< `item.` + 정의 + `-` + 16 진 16 자가 `LedgerConstant::kMaxAssetIDSize` 안에 든다

        /** @brief 빈 id 입니다. 리플렉션 읽기와 칸 기본값이 쓴다. */
        LedgerAssetID() = default;

        /** @brief @p text 가 규칙에 맞으면 그 값, 아니면 비어 있습니다. */
        [[nodiscard]] static optional<LedgerAssetID> tryParse( string_view text );
        /** @brief 종류 @p type 의 접두에 @p name 을 붙인 id 입니다. 붙인 글이 규칙 밖이거나 @p type 로 읽히지 않으면 비어 있습니다. */
        [[nodiscard]] static optional<LedgerAssetID> make( LedgerAssetType type, string_view name );
        /** @brief 인스턴스 아이템 id `item.<정의>-<16 진 16>` 입니다. 정의가 `[0-9a-z_]` 1..`kMaxItemDefIDSize` 밖이거나 @p instanceID 가 0 이면 비어 있습니다. */
        [[nodiscard]] static optional<LedgerAssetID> makeItemInstance( string_view defID, uint64 instanceID );
        /** @brief @p text 가 규칙에 맞으면 그 값, 아니면 빈 id 입니다. 빈 id 는 원장 · 처리기가 거절하므로, 받은 글을 그대로 넘겨 서버의 거절을 받는 자리(보내는 쪽 개발 도구 · 부하 봇)가 씁니다. 서버 로직은 쓰지 않는다. */
        [[nodiscard]] static LedgerAssetID parseOrEmpty( string_view text );
        /** @brief @p text 가 규칙에 맞으면 true 입니다. 값을 들지 않고 거르기만 하는 자리(카탈로그 읽기 · 조기 거절)가 씁니다. */
        [[nodiscard]] static bool isValid( string_view text );

        const string& getText() const { return _text; }
        bool          isEmpty() const { return _text.empty(); }
        /** @brief 종류입니다. 빈 id 는 Custom 입니다. */
        [[nodiscard]] LedgerAssetType getType() const;
        /** @brief 종류 접두 뒤의 글입니다. Custom 은 글 전체, 인스턴스 아이템은 `<정의>-<16 진>` 입니다. */
        [[nodiscard]] string_view getName() const;
        /** @brief 정의 id 입니다. 인스턴스 아이템은 `item.<정의>`, 그 밖은 자기 자신입니다. */
        [[nodiscard]] LedgerAssetID getDefinitionID() const;
        /** @brief 인스턴스 아이템의 개체 id(`makeItemInstance` 의 @p instanceID)입니다. 그 밖의 종류는 비어 있습니다. */
        [[nodiscard]] optional<uint64> getInstanceID() const;
        /** @brief @p amount 가 이 자산의 이동 수량으로 맞으면 true 입니다. 빈 id 는 false, 인스턴스 아이템은 1 만, 그 밖은 1..`LedgerConstant::kMaxAmount` 입니다. */
        [[nodiscard]] bool isValidAmount( int64 amount ) const;

        bool operator==( const LedgerAssetID& other ) const { return _text == other._text; }
        bool operator!=( const LedgerAssetID& other ) const { return _text != other._text; }
        bool operator<( const LedgerAssetID& other ) const { return _text < other._text; }

        /** @brief 읽은 값이 빈 id 이거나 규칙에 맞는지 봅니다(`REFLECT( ReadValidate )`). 규칙 밖이면 오류를 적어 읽기가 거절된다. */
        void validateRead( ValidationContext& context ) const;

    private:
        // 글을 받는 생성자는 두지 않는다 — 리플렉션이 생성자를 모두 등록해 검사 없이 id 를 만드는 길이 된다. `tryParse` 가 빈 id 에 글을 넣는다.
        PROPERTY( MaxCount = LedgerConstant::kMaxAssetIDSize )
        string _text;
    };

    /** @brief 이동 한 다리입니다. @p _from 에서 @p _to 로 @p _assetID 를 @p _amount(1 이상)만큼 옮깁니다. */
    REFLECT()
    struct SW_GAME_API LedgerPosting
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerHolder _from{};
        PROPERTY()
        LedgerHolder _to{};
        PROPERTY()
        LedgerAssetID _assetID{}; ///< 빈 id 는 원장이 이동 앞에서 거절한다(`LedgerStore::stageTransfer`)
        PROPERTY()
        int64 _amount{ 0 };

        /** @brief 분개 내용 해시의 재료를 씁니다(`LedgerHolder::write`). */
        static void write( BitWriter& outWriter, const LedgerPosting& posting );
    };

    /**
     * @brief 자산 하나와 그 수량(1 이상)입니다. 거래 항목 · 우편 첨부 · 상점 상품의 가격 · 지급(`<Price asset amount>` · `<Grant asset amount>`)이 이 형식이다. 온라인 메시지 · 레코드에 스키마 결합형으로 실린다.
     * @details 규칙 밖 자산 id 는 읽기가 거절하고(`LedgerAssetID::validateRead`), 빈 id · 0 이하 수량은 쓰는 쪽 검사(거래 상태 기계 · `ServiceMailStore::isValidMessage` · 상품 카탈로그 읽기)가 거절한다.
     *          계정 잔액은 음수(빚)가 될 수 있고 레코드 판을 들어 따로 `LedgerBalance` 다.
     *          상품 카탈로그 읽기(`OfferCatalog`)가 `XMLFields::readProperties` 로 읽어 키트 DLL 이 `StaticType()` 을 부르므로 내보낸다.
     */
    REFLECT()
    struct SW_GAME_API LedgerAssetAmount
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerAssetID _assetID{};
        PROPERTY()
        int64 _amount{ 0 };
    };

    /** @brief 장비 개체의 부옵션 하나입니다(`RolledOption` 과 뜻이 같다. Online 층은 Gameplay 를 include 하지 않는다). */
    REFLECT()
    struct SW_GAME_API LedgerItemOption
    {
        REFLECT_BODY();
        static constexpr int32 kMaxIDSize = 48;

        PROPERTY( MaxCount = LedgerItemOption::kMaxIDSize )
        string _id{};
        PROPERTY()
        int32 _value{ 0 };
    };

    /**
     * @brief 장비 개체 하나의 상태입니다(`InventorySlot` 의 같은 이름 칸과 뜻이 같다). 원장 레코드(`ledger_item`)와 거래 창이 함께 쓴다.
     * @details 서버가 발행(Mint) 이동에 실어 만든다. 그 뒤로는 주인이 바뀔 때 `_transferLeft` 가 줄고, 주인의 작업장 명령(강화 · 마모 · 수리)을 서버가 판정해 고친다(`LedgerStore::stageItemState`).
     *          클라이언트가 상태를 보내는 길은 없다. 거래 창은 제시한 뒤 상태가 바뀐 장비를 정산하지 않는다.
     */
    REFLECT()
    struct SW_GAME_API LedgerItemState
    {
        REFLECT_BODY();
        static constexpr int32   kMaxSockets         = 8; ///< `InventorySlot::kMaxSockets` 와 같다(Online 층은 Gameplay 를 include 하지 않는다)
        static constexpr int32   kMaxEnhanceLevel    = 999;
        static constexpr int32   kMaxOptionLines     = 8;
        static constexpr int32   kDurabilityBitCount = 32; ///< 내용 해시에 넣는 `float32` 비트 수
        static constexpr int32   kMaxPastForms       = 8;
        static constexpr float32 kMaxDurability      = 1000000.0f;
        static constexpr int32   kUnlimitedTransfer  = -1; ///< `_transferLeft` 의 "제한 없음"

        PROPERTY( MaxCount = LedgerItemState::kMaxSockets )
        vector<LedgerAssetID> _listSocketed{}; ///< 어빌리티 칸에 끼운 아이템 정의 `item.<정의>`(칸 번호 순서, 빈 칸은 빈 id)
        PROPERTY( MaxCount = LedgerItemState::kMaxOptionLines )
        vector<LedgerItemOption> _listRoll{}; ///< 굴려 붙은 부옵션
        PROPERTY( MaxCount = LedgerItemState::kMaxPastForms )
        vector<LedgerAssetID> _listPastForm{}; ///< 진화를 되돌릴 앞 아이템 정의 `item.<정의>`
        PROPERTY( Min = 0 )
        int32 _declinedLevel{ 0 }; ///< `EvolutionRecord::_declinedLevel`
        PROPERTY( Min = 0.0 )
        float32 _durability{ 0.0f };
        PROPERTY( Min = -1 )
        int32 _transferLeft{ kUnlimitedTransfer }; ///< 다른 계정으로 더 넘어갈 수 있는 횟수(거래 · 우편 · 장터 · 창고 공통). -1 은 제한 없음
        PROPERTY( Min = 0, Max = 999 )
        int32 _enhanceLevel{ 0 };
        PROPERTY( Min = 0 )
        int32 _enhanceFailCount{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bBound{ SW_FALSE }; ///< 귀속 장비다. 원장이 계정에서 소각이 아닌 곳으로 가는 이동을 거절한다(WoW soulbound)

        /** @brief 칸 수 · 글 길이 · 단계가 범위 안이고 끼운 것 · 앞 형태가 아이템 정의이면 true 입니다. */
        [[nodiscard]] bool isValid() const;
        /** @brief 다른 계정으로 넘길 수 있으면 true 입니다(귀속이 아니고 이전 횟수가 남았다). 거래 제시와 원장 이동이 같은 규칙을 본다. */
        [[nodiscard]] bool isTransferable() const { return _bBound != SW_TRUE && _transferLeft != 0; }
        /** @brief 분개 내용 해시의 재료를 씁니다(`LedgerHolder::write`). */
        static void write( BitWriter& outWriter, const LedgerItemState& state );
        /** @brief 분개 내용 해시의 재료가 같으면 true 입니다. 거래가 제시한 상태와 지금 상태를 견준다. */
        [[nodiscard]] static bool isSame( const LedgerItemState& left, const LedgerItemState& right );
    };

    /** @brief 인스턴스 아이템 하나와 그 상태입니다. 발행 요청과 거래 창의 항목이 이 형식이다. 거래 키트 DLL 이 `StaticType()` 을 부르므로 내보낸다. */
    REFLECT()
    struct SW_GAME_API LedgerItem
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerAssetID _assetID{};
        PROPERTY()
        LedgerItemState _state{};
    };

    /**
     * @brief 잔액 하나입니다. 계정 잔액은 환불 회수로 음수(빚)가 될 수 있습니다.
     * @details 온라인 메시지(경제, 관리자, 우편함 응답)에 스키마 결합형으로 실립니다. 규칙 밖 자산 id 는 와이어 읽기가 거절한다(`LedgerAssetID::validateRead`).
     *          `_version` 은 저장소 레코드의 버전이라 `PROPERTY` 가 아니며 와이어에 싣지 않습니다.
     */
    REFLECT()
    struct LedgerBalance
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerAssetID _assetID{};
        PROPERTY()
        int64  _amount{ 0 };
        uint64 _version{ 0 }; ///< 레코드 버전. 0 이면 레코드가 없다(잔액 0)

        bool isDebt() const { return _amount < 0; }
    };

    /** @brief 이동을 요청한 쪽입니다. 감사와 내역 표시에 쓰며, 저장 값이라 순서를 바꾸면 안 됩니다. */
    ENUM()
    enum class LedgerInstigatorType : uint8
    {
        System = 0, ///< 서버 로직(보상, 만료, 예약 작업)
        Player,     ///< 플레이어 요청(구매, 거래, 수령)
        Admin,      ///< GM 도구
        Count,
    };

    /**
     * @brief 원장 결과 하나가 키트 응답에 내는 오류 코드(`OnlineError`)입니다. 적용됐으면 둘 다 `kOk` 다.
     * @details 다리를 누가 정했는지로 갈린다. 서버가 정한 이동(우편 수령)의 잔액 부족 · 규칙 위반은 요청 탓이 아니라 `kUnavailable` 이다.
     */
    struct LedgerResultError
    {
        uint16 _byRequest{ 0 }; ///< 요청이 다리를 정한 이동(GM 지급 · 구매 · 길드 창고 — `LedgerStore::toRequestResult`)
        uint16 _byServer{ 0 };  ///< 서버가 다리를 정한 이동(`MailboxStoreLogic`)
    };

    /** @brief 원장 호출의 결과입니다. */
    ENUM( Data = "LedgerResultError" )
    enum class LedgerResult : uint8
    {
        Ok                ENUMERATOR( Data = { OnlineError::kOk, OnlineError::kOk } ) = 0,                     ///< 적용했거나, 같은 분개 키로 이미 적용돼 있었다(`_bReplayed`)
        InsufficientFunds ENUMERATOR( Data = { OnlineError::kInsufficientFunds, OnlineError::kUnavailable } ), ///< 계정이나 에스크로 잔액이 모자라거나, 빚이 있는 재화를 쓰려 했다(`_failedPostingIndex`)
        CapExceeded       ENUMERATOR( Data = { OnlineError::kCapExceeded, OnlineError::kCapExceeded } ),       ///< 계정 잔액 상한을 넘는다(`_failedPostingIndex`)
        JournalKeyReused  ENUMERATOR( Data = { OnlineError::kInvalidRequest, OnlineError::kUnavailable } ),    ///< 같은 분개 키에 다른 내용이다. 다시 쓴 멱등 키이거나 이미 쓰인 영수증이다
        Conflict          ENUMERATOR( Data = { OnlineError::kBusy, OnlineError::kBusy } ),                     ///< 버전 충돌이 재시도 상한을 넘었다. 부르는 쪽이 같은 키로 다시 한다
        Invalid           ENUMERATOR( Data = { OnlineError::kInvalidRequest, OnlineError::kUnavailable } ),    ///< 규칙 위반(레그 수, 금액, 같은 보유자끼리, 시스템끼리, 글자 규칙, 쓰기 상한)
        Unavailable       ENUMERATOR( Data = { OnlineError::kUnavailable, OnlineError::kUnavailable } ),       ///< 저장소 오류로 적용됐는지 모른다(같은 키로 다시 하면 판명된다)
        AccountDeleted    ENUMERATOR( Data = { OnlineError::kInvalidRequest, OnlineError::kInvalidRequest } ), ///< 다리의 계정이 탈퇴로 지워졌다(묘비 `ledger_tombstone`). 받을 이도 거둘 잔액도 없다
        Count,
    };

    /** @brief 분개를 운영 롤백으로 거꾸로 적지 못하는 까닭입니다. `None` 이면 적을 수 있습니다. GM 응답(`AdminRollbackLine`)이 그대로 싣는다. */
    ENUM()
    enum class LedgerRevertBlockReason : uint8
    {
        None = 0,
        Rollback,        ///< 이미 롤백이 적은 분개다(되돌린 것을 다시 되돌리지 않는다)
        AccountDeletion, ///< 탈퇴 소각
        Escrow,          ///< 맡김 다리 — 우편 · 거래 레코드는 남는데 맡긴 자산만 빠진다
        ItemInstance,    ///< 인스턴스 아이템 — 소유 · 장착 · 상태 레코드가 따로 있다
    };

    /** @brief 자산마다 계정 잔액 상한과 계정 사이 이전 가능 여부를 알려 주는 인터페이스입니다. 화폐 카탈로그가 구현합니다. */
    class ILedgerPolicy
    {
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kEconomy; ///< 이 인터페이스를 내는 키트다. 받는 키트의 의존 이름이 여기서 나온다(`OnlineServerKit`)

        ILedgerPolicy()          = default;
        virtual ~ILedgerPolicy() = default;

        ILedgerPolicy( const ILedgerPolicy& )            = default;
        ILedgerPolicy& operator=( const ILedgerPolicy& ) = default;

        /** @brief @p assetID 의 계정 잔액 상한입니다. 0 이하면 상한이 없다는 뜻이지만 그래도 `kMaxBalance` 를 넘지 못합니다. 저장소 스레드에서 불리므로 읽기만 해야 합니다. */
        virtual int64 getBalanceCap( string_view assetID ) const = 0;
        /**
         * @brief @p assetID 가 한 계정에서 다른 계정으로(길드 창고처럼 중간 보유자를 거쳐서도) 옮겨져도 되면 true 입니다. 저장소 스레드에서 불린다.
         * @details 유료 재화는 맡긴 당사자가 허용한 권한 안에서만 다른 계정으로 간다(사용자 결정 2026-11-12, 감사 O-10). 이전 가능 여부는 정의의 속성이고 모든 통로가
         *          같은 것을 본다(PlayFab Economy v2 · Steam Inventory).
         */
        virtual bool isTransferable( string_view assetID ) const = 0;
        /** @brief 발행처(Mint)에서 수량으로 내보낼 수 없고 개체로만 발행하는 자산이면 true 입니다(장비). 원장이 그 수량 다리를 `Invalid` 로 거절한다. 아이템 정의를 모르는 정책은 false. */
        virtual bool needsInstance( string_view /*assetID*/ ) const { return false; }
        /**
         * @brief `needsInstance` 인 정의 @p assetID 의 새 개체를 만듭니다. id 와 부옵션은 @p seed(서버 보안 난수)에서만 나온다. 만들 수 없으면 비어 있습니다.
         * @details 모든 발행 통로(구매 · 우편 수령 · 캠페인 · GM 지급)가 `LedgerTransferRequest::issueInstances` 로 이것을 부른다. 저장소 스레드에서 불리므로 읽기만 해야 합니다.
         */
        [[nodiscard]] virtual optional<LedgerItem> issueItem( string_view /*assetID*/, uint64 /*seed*/ ) const { return nullopt; }
    };

    /** @brief 원장의 상한 값들입니다. */
    struct LedgerConstant
    {
        static constexpr int32 kMaxPostingCount            = 16;                   ///< 한 이동의 다리 수
        static constexpr int32 kMaxHolderBalanceCount      = kMaxPostingCount * 2; ///< 분개 하나에 적는 보유자 잔액 수의 상한(다리 수의 두 배)
        static constexpr int32 kMaxItemInstancesPerAccount = 512;                  ///< 계정이 가진 장비 개체 수의 상한. 지갑 응답 하나가 싣는 잔액 수(`OnlineLimit::kMaxBalanceCount`)의 반이다
        static constexpr int64 kMaxAmount                  = 1000000000000000ll;   ///< 레그 하나와 잔액 하나의 상한(10^15). 레그 16 개의 합이 int64 안에 들어간다
        static constexpr int64 kMaxBalance                 = kMaxAmount;
        static constexpr int32 kMaxAssetIDSize             = 48;
        static constexpr int32 kMaxStoredTextSize          = 512; ///< 저장 레코드 안 글(메모 · 에스크로 표식) 하나의 최대 길이
        static constexpr int32 kMaxReasonSize              = 32;
        static constexpr int32 kMaxMemoSize                = 256;
        static constexpr int32 kMaxJournalKeySize          = 200;
        static constexpr int32 kMaxJournalScopeSize        = 32; ///< `tryMakeFromToken` 의 범위(`rcpt.<스토어>` · `mail.claim`) 길이
        /// `tryMakeFromToken` 이 16 진으로 펴는 토큰 바이트(83). 범위 상한 + '/' + 16 진이 분개 키 상한에 들도록 키 상한에서 낸다 — 와이어(청약철회 거래 id)가 받은 토큰은 언제나 원장 키가 된다.
        static constexpr int32 kMaxTokenBytes = ( kMaxJournalKeySize - 1 - kMaxJournalScopeSize ) / 2;
    };

    /**
     * @brief 이동 요청 하나입니다. 다리 여럿이 모두 적용되거나 아무것도 적용되지 않습니다.
     * @details `_journalKey` 가 멱등 키이다. 같은 키로 다시 오면 다시 적용하지 않고 처음 결과를 돌려준다. 다리나 사유가 다르면 `JournalKeyReused` 이다.
     *          정책은 생성자에서만 받고 빌려 쓰므로 일(work)이 끝날 때까지 살아 있어야 한다. 기본 생성자가 없어 정책을 빠뜨린 요청은 컴파일되지 않는다.
     *          `_bAllowDebt` 는 환불 회수(이미 써 버린 재화를 거둠)에서만 켠다. 켜면 보낸 계정 잔액이 음수(빚)가 되어도 적용한다.
     *          빚이 있는 동안 그 재화를 쓰는 이동은 잔액이 더 줄어들어 모두 `InsufficientFunds` 이고, 받는 이동이 빚을 먼저 갚는다.
     *          맡김은 빚을 지지 않는다.
     */
    struct SW_GAME_API LedgerTransferRequest
    {
        vector<LedgerPosting> _listPosting;
        string                _journalKey;
        string                _reason; ///< 사유 코드 `[0-9a-z_.]`("shop.buy", "trade.settle", "mail.claim", "admin.grant", "refund.revoke")
        string                _memo;   ///< 자유 글(GM 메모 · 티켓 번호), UTF-8
        UnixMilliseconds      _time;   ///< 서버 벽시계
        uint64                _instigatorID;
        LedgerInstigatorType  _instigatorType;
        uint8                 _bAllowDebt;
        uint8                 _bOwnerStorage;  ///< 보낸 계정 본인의 보관함(개인 창고)에 맡기는 이동이다. 귀속 장비도 맡김(Escrow)으로 간다(WoW 은행). 창고 맡기기만 켠다
        vector<LedgerItem>    _listMintItem;   ///< 발행(Mint)에서 나가는 인스턴스 아이템 다리마다 그 상태 하나. 상태 없는 발행은 원장이 `Invalid` 로 거절한다
        LedgerAssetID         _previousFormID; ///< 진화 · 되돌리기만. 같은 이동이 소각하는 앞 개체이며, 원장이 발행하는 개체 하나를 그 처음 개체에 잇는다(`LedgerStore::readItemTrace`)

        /** @brief @p policy 로 계정 상한을 보는 요청을 만듭니다. */
        explicit LedgerTransferRequest( const ILedgerPolicy& policy );

        /**
         * @brief 정책 없는 요청을 만듭니다. 계정으로 들어오는 다리가 인스턴스 아이템뿐인 이동(맡김 · 소각 · 인스턴스 아이템)에만 씁니다.
         * @details 이 요청에 계정으로 들어오는 다른 다리가 있으면 원장이 `Invalid` 로 거절한다. 상한 없는 정책을 대신 넘기면 나중에 다리가 바뀔 때 상한을 조용히 건너뛰므로 막히는 쪽으로 둔다.
         */
        [[nodiscard]] static LedgerTransferRequest makeWithoutPolicy();

        /**
         * @brief 검증된 id 로 다리 하나를 더합니다.
         * @details 글을 받는 판은 두지 않는다. 틀린 글이 빈 id 로 바뀌어 원장 거절로만 드러났다. 글을 든 쪽은 읽는 경계에서 `LedgerAssetID::tryParse` 로 바꾸고 틀리면 오류로 멈춘다.
         */
        void addPosting( const LedgerHolder& from, const LedgerHolder& to, const LedgerAssetID& assetID, int64 amount );
        /** @brief 플레이어 @p accountID 가 @p now 에 요청한 이동으로 적습니다(`_instigatorID` · `_instigatorType` · `_time`). */
        void setPlayerInstigator( uint64 accountID, UnixMilliseconds now );
        /**
         * @brief 발행 다리 중 @p policy 가 개체로만 발행하는 자산(장비)을 한 개마다 새 개체 다리로 바꾸고 그 상태를 `_listMintItem` 에 싣습니다.
         * @details @p seed 는 서버 보안 난수이고 커밋 재시도 바깥에서 한 번 뽑는다(충돌 재시도가 같은 개체를 짠다). 0 은 뽑지 않은 것이라 발행할 장비가 있으면 거절한다 — 같은 id 를 다시 내지 않게. 같은 키의 다음 요청은 다른 개체를 뽑으므로 부르는 쪽이 저장된 답으로 재생한다.
         * @return @p seed 가 0 이거나 정책이 개체를 만들지 못하거나 다리가 `LedgerConstant::kMaxPostingCount` 를 넘으면 false 입니다. 그때 요청은 바뀌지 않습니다.
         */
        [[nodiscard]] bool issueInstances( const ILedgerPolicy& policy, uint64 seed );
        /** @brief 자산 목록을 발행할 때의 다리 수입니다. 장비는 한 개가 한 다리다. `LedgerConstant::kMaxPostingCount` 를 넘으면 그 상한 + 1 입니다 — 보내기 전에 받을 수 있는 양인지 본다. */
        [[nodiscard]] static int32 computeIssuePostingCount( const ILedgerPolicy& policy, const vector<LedgerAssetAmount>& listAsset );

        /** @brief 계정 상한 정책입니다. `makeWithoutPolicy` 로 만든 요청만 null 입니다. */
        [[nodiscard]] const ILedgerPolicy* findPolicy() const { return _pPolicy; }

        /** @brief 사유 코드 규칙(`[0-9a-z_.]`, 1..`LedgerConstant::kMaxReasonSize`)에 맞으면 true 입니다. */
        [[nodiscard]] static bool isValidReason( string_view reason );

    private:
        explicit LedgerTransferRequest( const ILedgerPolicy* pPolicy );

    private:
        const ILedgerPolicy* _pPolicy;
    };

    /** @brief 이동으로 잔액이 바뀐 계정 하나와 그 자산의 이동 뒤 잔액입니다. 키트 서비스가 이 계정에 잔액 바뀜을 알린다. */
    struct LedgerBalanceChange
    {
        uint64        _accountID{ 0 }; ///< `LedgerHolder::_accountID` 와 같은 계정 id(`AccountID`)
        LedgerBalance _balance{};
    };

    /** @brief 이동 결과입니다. 성공이면 관여한 계정과 맡김 보유자의 이동 뒤 잔액을 담습니다. */
    struct LedgerTransferResult
    {
        struct HolderBalance
        {
            LedgerHolder  _holder{};
            LedgerBalance _balance{};
        };

        vector<HolderBalance> _listHolderBalance{};
        string                _journalKey{};
        UnixMilliseconds      _time{};
        optional<int32>       _failedPostingIndex; ///< 거절한 다리 번호(다리 하나를 가리킬 수 없으면 비어 있다)
        LedgerResult          _result{ LedgerResult::Invalid };
        uint8                 _bReplayed{ SW_FALSE };

        /** @brief 계정 보유자의 이동 뒤 잔액을 @p outListChange 뒤에 붙입니다. 맡김 · 시스템 보유자는 알릴 계정이 없어 뺀다. */
        void appendAccountChanges( vector<LedgerBalanceChange>& outListChange ) const
        {
            for ( const HolderBalance& holderBalance : _listHolderBalance )
            {
                if ( holderBalance._holder._type == LedgerHolderType::Account )
                    outListChange.push_back( LedgerBalanceChange{ holderBalance._holder._accountID, holderBalance._balance } );
            }
        }
    };

    /** @brief 분개 한 건입니다. */
    struct LedgerJournalEntry
    {
        vector<LedgerPosting> _listPosting{};
        string                _journalKey{};
        string                _reason{};
        string                _memo{};
        UnixMilliseconds      _time{};
        uint64                _instigatorID{ 0 };
        uint64                _contentHash{ 0 }; ///< 레그, 사유, 빚 허용의 해시. 같은 키의 다른 내용을 판정한다
        LedgerInstigatorType  _instigatorType{ LedgerInstigatorType::System };

        /** @brief 보유자 @p holder 의 자산별 증감(받으면 +, 내면 -)을 @p outListChange 에 더합니다. 그 보유자와 상관없는 다리는 건너뛴다(플레이어 내역 · GM 조회가 같은 셈을 쓴다). */
        void collectChanges( const LedgerHolder& holder, vector<LedgerBalance>& outListChange ) const
        {
            for ( const LedgerPosting& posting : _listPosting )
            {
                const int64 sign = posting._to == holder ? 1 : ( posting._from == holder ? -1 : 0 );
                if ( sign == 0 )
                    continue;
                LedgerBalance* pChange = VectorUtil::findBy<&LedgerBalance::_assetID>( outListChange, posting._assetID );
                if ( pChange == nullptr )
                {
                    pChange           = &outListChange.emplace_back();
                    pChange->_assetID = posting._assetID;
                }
                pChange->_amount += sign * posting._amount;
            }
        }
    };

    /** @brief 분개 키를 만듭니다. 형식은 `<범위>/<꼬리>` 이며, 범위는 `[0-9a-z_.]` 32 자 이하입니다. */
    struct SW_GAME_API LedgerJournalKey
    {
        /** @brief 클라이언트 멱등 키(128 비트)로 `<범위>/<16 진 32>` 키를 만듭니다. */
        static string makeFromIdempotency( string_view scope, uint64 keyHigh, uint64 keyLow );
        /** @brief 바깥 토큰(영수증 거래 id, 우편 키, 거래 id)으로 `<범위>/<토큰 바이트의 16 진>` 키를 만듭니다. 범위가 틀리거나(`kMaxJournalScopeSize` 초과 포함) 토큰이 비거나 `kMaxTokenBytes` 를 넘으면 false 입니다. 만든 키는 늘 `kMaxJournalKeySize` 안입니다. */
        [[nodiscard]] static bool tryMakeFromToken( string_view scope, string_view token, string& outKey );
        static string             makeAccountScope( uint64 accountID );    ///< `acct.<16 진 16>`
        static string             makeAdminScope( uint64 adminAccountID ); ///< `gm.<16 진 16>`
        /** @brief 범위 규칙(`[0-9a-z_.]`, 1..`LedgerConstant::kMaxJournalScopeSize`)에 맞으면 true 입니다. `tryMakeFromToken` 이 같은 규칙으로 거른다. */
        [[nodiscard]] static bool isValidScope( string_view scope );
        /** @brief 분개 키 규칙(저장소 키 글자, 1..`LedgerConstant::kMaxJournalKeySize`, 앞뒤가 아닌 `/` 하나 이상)에 맞으면 true 입니다. */
        [[nodiscard]] static bool isValid( string_view journalKey );
    };
} // namespace sw

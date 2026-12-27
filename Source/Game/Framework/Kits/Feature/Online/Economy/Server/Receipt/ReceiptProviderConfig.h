/**
 * @file ReceiptProviderConfig.h
 * @brief 실제 영수증 검증 제공자 하나의 설정과, 그 설정으로 제공자를 만드는 그룹 계약(`OnlineProviderGroup<ReceiptProviderConfig>`)입니다(OnlineKits H3).
 * @details - 설정 파일은 `{"providers":[{"kind":"steam","appId":"480","keySecretEnvironment":"<변수>","sandbox":false,"reportPoll":3600,"buyerBinding":"linkedLogin","buyerLoginProvider":"steam"},
 *            {"kind":"google","packageName":"com.example.game","serviceAccountEnvironment":"<변수>","voidedPoll":3600,"buyerBinding":"accountToken"},
 *            {"kind":"apple","issuerId":"<발급자 id>","keyId":"<키 id>","bundleId":"com.example.game","signingKeySecretEnvironment":"<변수>","rootCertificateFile":"Config/AppleRootCA-G3.pem","historyPoll":3600,"buyerBinding":"accountToken"}]}` 이다. 자격(퍼블리셔 키, 서비스 계정 키)은
 *            파일에 쓰지 않고 환경 변수에서 읽는다. 변수가 없거나 자격이 틀리면 서버 기동이 실패한다(가짜로 대신 뜨지 않는다). 설정 파일이 없으면 실제 제공자를 만들지 않는다.
 *          - `buyerBinding` 은 필수다(`ReceiptBuyerBinding`): 스팀은 `linkedLogin`(그때 `buyerLoginProvider` 도 필수), 구글 · 애플은 `accountToken`, 어느 스토어든 구매자를 묶지 않으려면 `none` 을 적는다. `none` 은 기동 때 경고한다.
 *          - 개발 구성은 `{"kind":"fake"}` 항목(종류 이름은 개발 기능 DLL 이 `EconomyDevExtension` 으로 올린다, 다른 키 없음)으로 가짜 스토어를 고른다. 배포는 그 종류가 없어 "모르는 종류" 오류로 기동이 멈춘다.
 *          - `baseUrl` · `tokenURL` 은 비우면 제공자의 공식 주소이고, 가짜 서버(테스트)를 가리킬 때만 쓴다. `https://` 주소가 있는데 신뢰 파일(CA 번들 PEM)이 없으면 오류다.
 *          - 제공자는 응답을 자기만 회수하므로 제공자마다 HTTP 클라이언트 하나를 둔다. 경제 서비스와 레지스트리를 내린 뒤에 그룹을 `shutdown` 해야 한다(레지스트리가 제공자를 빌려 쓴다).
 *          제품 이름(`steam` · `google` · `apple`)은 이 설정의 `kind` 값과 `Provider/<제품>/` 안에만 쓴다. 애플은 응답 JWS 의 `x5c` 사슬을 설정의 루트 인증서 파일까지 이어 확인한다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/IReceiptValidator.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <variant>

// 제공자 파일의 항목은 종류마다 반사 구조체 하나로 읽고(`OnlineProviderEntry::readSettings`) 그 구조체를 그대로 든다. 받는 키는 그 구조체의 칸과 `kind` 뿐이라 다른 스토어의 키도 철자 오류와 같이 거절된다.
// 환불 조회 주기는 1 분 이상이고 적지 않으면 1 시간이다.
namespace sw
{
    /** @brief 모든 스토어 항목에 있는 칸입니다. 구매자 규칙 글은 스토어마다 받는 값이 달라 읽은 뒤 검사해 `ReceiptProviderConfig::_buyerRule` 에 담는다. */
    REFLECT()
    struct ReceiptStoreEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _buyerBinding{};
        PROPERTY()
        string _buyerLoginProvider{};
        PROPERTY( Name = "baseUrl" )
        string _baseURL{}; ///< 비우면 제공자의 공식 주소
    };

    /** @brief `steam` 항목입니다. */
    REFLECT()
    struct SteamReceiptEntry : public ReceiptStoreEntry
    {
        REFLECT_BODY();
        PROPERTY( Required, Name = "appId" )
        string _appID{}; ///< 십진 숫자 글
        PROPERTY( Required )
        string _keySecretEnvironment{}; ///< 퍼블리셔 웹 API 키를 담은 환경 변수 이름
        PROPERTY()
        bool _bSandbox{ false };
        PROPERTY( Min = 60, Units = s )
        Duration _reportPoll{ Duration::fromHours( 1 ) };
    };

    /** @brief `google` 항목입니다. */
    REFLECT()
    struct GoogleReceiptEntry : public ReceiptStoreEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _packageName{};
        PROPERTY( Required )
        string _serviceAccountEnvironment{}; ///< 서비스 계정 JSON 을 담은 환경 변수 이름
        PROPERTY( Name = "tokenUrl" )
        string _tokenURL{}; ///< 비우면 서비스 계정의 `token_uri`
        PROPERTY( Min = 60, Units = s )
        Duration _voidedPoll{ Duration::fromHours( 1 ) };
    };

    /** @brief `apple` 항목입니다. */
    REFLECT()
    struct AppleReceiptEntry : public ReceiptStoreEntry
    {
        REFLECT_BODY();
        PROPERTY( Required, Name = "issuerId" )
        string _issuerID{}; ///< 앱 스토어 커넥트 발급자 id
        PROPERTY( Required, Name = "keyId" )
        string _keyID{}; ///< 서명 키 id
        PROPERTY( Required, Name = "bundleId" )
        string _bundleID{};
        PROPERTY( Required )
        string _signingKeySecretEnvironment{}; ///< 서명 키(.p8 PEM)를 담은 환경 변수 이름
        PROPERTY( Required )
        string _rootCertificateFile{}; ///< 애플 루트 인증서(Apple Root CA - G3) PEM 파일(프로젝트 루트 기준)
        PROPERTY()
        bool _bSandbox{ false };
        PROPERTY( Min = 60, Units = s )
        Duration _historyPoll{ Duration::fromHours( 1 ) };
    };

    class OnlineProviderClients;

    struct OnlineProviderEntry;

    /** @brief 영수증 제공자 하나의 설정입니다. 종류의 항목을 읽은 그대로 듭니다. */
    struct SW_KIT_SERVER_API ReceiptProviderConfig
    {
        using Provider = IReceiptValidator;
        using Entry    = std::variant<SteamReceiptEntry, GoogleReceiptEntry, AppleReceiptEntry>;

        static constexpr const utf8* kProvidersOption = "_receiptProvidersFile";
        static constexpr const utf8* kTrustOption     = "_receiptTrustFile";

        string           _kind{};      ///< 제공자 종류(`steam`, `google`, `apple`)
        Entry            _entry{};     ///< 종류의 항목
        ReceiptBuyerRule _buyerRule{}; ///< 구매자를 계정과 어떻게 잇는가(`buyerBinding` · `buyerLoginProvider`, 필수)

        /** @brief 제공자 파일(`OnlineProviderFile::read`)의 항목 하나를 읽습니다. 모르는 키, 모르는 종류, 빠진 필수 키는 오류입니다. 철자가 틀린 설정이 조용히 기본값이 되지 않게 한다. */
        [[nodiscard]] static expected<void> readEntry( const OnlineProviderEntry& entry, ReceiptProviderConfig& outConfig );
        /** @brief 비밀을 읽고 HTTP 클라이언트를 시작해 TLS 를 등록한 뒤 검증기를 만듭니다. 구매자를 묶지 않는 설정(`none`)은 경고합니다. */
        [[nodiscard]] static expected<unique_ptr<IReceiptValidator>> createProvider( const ReceiptProviderConfig& config, string_view trustFile, OnlineProviderClients& clients );

        [[nodiscard]] string_view getProviderName() const { return _kind; }
    };
} // namespace sw

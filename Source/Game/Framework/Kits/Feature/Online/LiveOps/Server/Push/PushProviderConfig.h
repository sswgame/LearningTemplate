/**
 * @file PushProviderConfig.h
 * @brief 실제 푸시 제공자 하나의 설정과, 그 설정으로 제공자를 만드는 그룹 계약(`OnlineProviderGroup<PushProviderConfig>`)입니다(OnlineKits G4).
 * @details - 설정 파일은 `{"providers":[{"type":"fcm","serviceAccountEnvironment":"<변수>","tokenUrl":"…","sendUrl":"…"},
 *            {"type":"apns","keyEnvironment":"<변수>","keyId":"…","teamId":"…","topic":"<번들 id>","sendUrl":"…"}]}` 이다. 자격(서비스 계정 키 · 인증 키)은 파일에 쓰지 않고
 *            환경 변수에서 읽는다. 변수가 없거나 키가 틀리면 서버 기동이 실패한다(가짜로 대신 뜨지 않는다). 설정 파일이 없으면 실제 제공자를 만들지 않는다.
 *          - 종류마다 쓸 수 있는 키가 정해져 있다(종류마다 반사 구조체 `FCMPushEntry` · `APNSPushEntry` 하나를 `OnlineProviderEntry::readSettings` 로 읽고 그 구조체를 그대로 든다). 다른 종류의 키는 철자 오류와 같이 거절한다.
 *            `tokenURL` · `sendURL` 은 비우면 제공자의 공식 주소이고, 가짜 서버(테스트)나 개발 환경(`apns` 샌드박스)을 가리킬 때만 쓴다. `https://` 주소가 있는데 신뢰 파일(CA 번들 PEM)이 없으면 오류다.
 *          - 제공자는 응답을 자기만 회수하므로 제공자마다 HTTP 클라이언트 하나를 둔다(`fcm` 은 HTTP/1.1, `apns` 는 HTTP/2). 발송기를 내린 뒤에 그룹을 `shutdown` 해야 한다(발송기가 제공자를 빌려 쓴다).
 *          - 개발 구성은 `{"type":"fake"}` 항목(종류 이름은 개발 기능 DLL 이 `LiveOpsDevExtension` 으로 올린다, 다른 키 없음)으로 가짜 제공자를 고른다. 배포는 그 종류가 없어 "모르는 종류" 오류로 기동이 멈춘다.
 *          제품 이름(`fcm` · `apns`)은 제공자의 `kProviderID` 에만 쓰고 `type` 도 그 상수와 견준다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/IPushNotificationProvider.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <variant>

namespace sw
{
    /** @brief 제공자 파일의 `fcm` 항목입니다. */
    REFLECT()
    struct FCMPushEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _serviceAccountEnvironment{}; ///< 서비스 계정 JSON 을 담은 환경 변수 이름(키는 설정 파일에 쓰지 않는다)
        PROPERTY( Name = "tokenUrl" )
        string _tokenURL{}; ///< 비우면 서비스 계정의 `token_uri`
        PROPERTY( Name = "sendUrl" )
        string _sendBaseURL{}; ///< 비우면 제공자의 공식 주소
    };

    /**
     * @brief 제공자 파일의 `apns` 항목입니다.
     * @details 재서명 최소 간격은 [20 분, 40 분]이다. APNs 는 20 분보다 자주 갱신하면 429 로 거절하고, 정기 재서명(`APNSPushProvider::kTokenRefresh`)보다 길면 토큰이 남았는데도 배달이 RateLimited 로 밀린다.
     */
    REFLECT()
    struct APNSPushEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _keyEnvironment{}; ///< 인증 키(.p8 PEM)를 담은 환경 변수 이름
        PROPERTY( Required, Name = "keyId" )
        string _keyID{};
        PROPERTY( Required, Name = "teamId" )
        string _teamID{};
        PROPERTY( Required )
        string _topic{}; ///< 번들 id(`apns-topic`)
        PROPERTY( Name = "sendUrl" )
        string _sendBaseURL{}; ///< 비우면 공식 주소. 개발 환경 주소를 여기에 쓴다
        PROPERTY( Required, Min = 1200, Max = 2400, Units = s )
        Duration _tokenRefreshMin{}; ///< 403 뒤 제공자 토큰을 다시 서명하기까지 지켜야 할 최소 간격
    };

    class OnlineProviderClients;

    struct OnlineProviderEntry;

    /** @brief 푸시 제공자 하나의 설정입니다. 종류의 항목을 읽은 그대로 듭니다. */
    struct SW_KIT_SERVER_API PushProviderConfig
    {
        using Provider = IPushNotificationProvider;
        using Entry    = std::variant<FCMPushEntry, APNSPushEntry>;

        static constexpr const utf8* kProvidersOption = "_pushProvidersFile";
        static constexpr const utf8* kTrustOption     = "_pushTrustFile";

        string _type{};  ///< 제공자 종류(`fcm` · `apns`)
        Entry  _entry{}; ///< 종류의 항목

        /** @brief 제공자 파일(`OnlineProviderFile::read`)의 항목 하나를 읽습니다. 모르는 키, 모르는 종류, 빠진 필수 키는 오류입니다. 철자가 틀린 설정이 조용히 기본값이 되지 않게 한다. */
        [[nodiscard]] static expected<void> readEntry( const OnlineProviderEntry& entry, PushProviderConfig& outConfig );
        /** @brief 비밀을 읽고 HTTP 클라이언트를 시작해 TLS 를 등록한 뒤 제공자를 만듭니다. 비밀이 없거나 키를 쓸 수 없으면 오류입니다. */
        [[nodiscard]] static expected<unique_ptr<IPushNotificationProvider>> createProvider( const PushProviderConfig& config, string_view trustFile, OnlineProviderClients& clients );

        [[nodiscard]] string_view getProviderName() const { return _type; }
    };
} // namespace sw

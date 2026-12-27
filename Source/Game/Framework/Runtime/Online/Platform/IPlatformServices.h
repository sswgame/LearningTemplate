/**
 * @file IPlatformServices.h
 * @brief 스토어 플랫폼(Steam · Epic …)의 클라이언트 쪽 서비스 계약입니다 — 업적 · 통계 · 클라우드 파일.
 * @details 게임 코드는 이 인터페이스만 부른다(언리얼 `IOnlineSubsystem` · 유니티 Game Services 와 같은 자리). 플랫폼 제품 이름은 구현 파일 안과 설정에만 쓴다.
 *          - 스토어 이름(`getStoreName`)이 서버 쪽 영수증 검증 제공자의 이름(`IReceiptValidator::getStoreName`, 경제 키트)과 같은 글이다 — 클라이언트가 결제 영수증을 서버로 보낼 때
 *            이 이름을 `storeName` 에 실으면 그 스토어의 검증기가 받는다(`PlatformStoreName`). 이름이 어긋나면 서버가 모르는 스토어로 거절한다.
 *          - 외부 SDK 는 이 파일도 구현도 링크하지 않는다. SDK 를 쥔 쪽(별도 플러그인 모듈)이 이 인터페이스를 구현한다. 리치 프레전스 · 로그인 티켓은 그 플러그인이 생길 때 쓰는 곳과 함께 더한다.
 *          - 동기 호출 모양이다(결과는 이번 프레임에 돌아오고 스토어에 쓰는 것은 SDK 가 비동기로 한다). `update` 를 프레임마다 부른다(SDK 콜백 펌프).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    /** @brief 스토어 이름 상수입니다. 서버의 영수증 검증 제공자(`IReceiptValidator::getStoreName`)와 같은 값이어야 합니다. */
    struct PlatformStoreName
    {
        static constexpr const utf8* kSteam  = "steam";
        static constexpr const utf8* kGoogle = "google"; ///< 서버 영수증 설정(`ReceiptProviderConfig`)의 종류 이름도 이 값이다
        static constexpr const utf8* kApple  = "apple";  ///< 서버 영수증 설정(`ReceiptProviderConfig`)의 종류 이름도 이 값이다
        static constexpr const utf8* kLocal  = "local";  ///< SDK 없는 로컬 구현(`LocalPlatformServices`). 서버에 이 이름의 영수증 검증기는 없다 - 결제를 보내면 모르는 스토어로 거절된다
    };

    /**
     * @class IPlatformServices
     * @brief 스토어 플랫폼 서비스 하나입니다. 게임 스레드에서만 부릅니다.
     */
    class IPlatformServices
    {
    public:
        IPlatformServices()          = default;
        virtual ~IPlatformServices() = default;

        IPlatformServices( const IPlatformServices& )            = delete;
        IPlatformServices& operator=( const IPlatformServices& ) = delete;

        /** @brief 이 플랫폼의 스토어 이름입니다(`PlatformStoreName`). 영수증 검증 제공자의 이름과 같습니다. */
        virtual const utf8* getStoreName() const = 0;
        /** @brief 업적 하나를 풉니다. 이미 풀렸어도 true 입니다. 모르는 업적 · 플랫폼 거절이면 false 입니다. */
        [[nodiscard]] virtual bool unlockAchievement( string_view achievementID ) = 0;
        /** @brief 통계 값을 정합니다(플랫폼의 업적 진행이 통계에 묶인 경우). */
        [[nodiscard]] virtual bool setStat( string_view statID, int64 value ) = 0;
        /** @brief 클라우드 저장 파일을 씁니다(같은 이름은 덮어쓴다). 바이트는 값으로 받아 구현이 저장소에 그대로 넘긴다(호출자는 옮겨 준다). */
        [[nodiscard]] virtual bool writeCloudFile( string_view fileName, vector<uint8> bytes ) = 0;
        /**
         * @brief 클라우드 저장 파일을 읽습니다. 읽었을 때만 @p outBytes 에 바이트가 있습니다.
         * @details 없는 파일(`Missing`)과 있는데 읽지 못한 파일(`Invalid` — 깨짐 · I/O 오류 · 쓸 수 없는 이름)을 가른다. 둘을 접으면 부르는 쪽이 읽지 못한 파일을 새 진행으로 덮는다.
         */
        [[nodiscard]] virtual ReadResult readCloudFile( string_view fileName, vector<uint8>& outBytes ) = 0;
        /** @brief 프레임마다 부릅니다(SDK 콜백 펌프). */
        virtual void update() = 0;
    };
} // namespace sw

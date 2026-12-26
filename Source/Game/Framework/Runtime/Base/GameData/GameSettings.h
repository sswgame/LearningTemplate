/**
 * @file GameSettings.h
 * @brief 게임플레이 씬 흐름, 다국어, 입력, 세이브 팩 설정과 커스텀 게임 데이터를 정의합니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/System/Config/PackEngineSettings.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    /** @brief 팩 밖에서 읽는 필수 데이터 한 줄(`<RequiredData kind pack/>`)입니다. 종류 하나에 팩 하나다. */
    REFLECT()
    struct SW_GAME_API RequiredDataParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _kind{};
        PROPERTY( Required )
        string _pack{};
    };

    class XMLCatalogRoot;
    class XMLNode;

    // ------------------------------------------------------------------------------
    // 1) GameSettings — 씬 흐름 · 입력 · 다국어 · 세이브 팩 설정과 범용 커스텀 설정
    // ------------------------------------------------------------------------------
    /**
     * @brief 씬 흐름, 기본 세이브, 다국어, 입력과 범용 게임플레이 튜닝 설정입니다.
     * @details 경로 필드는 `DataPath` 이다 — 값은 팩의 gamesettings 만 넣고 코드는 문자열로 채울 수 없다. 에셋 경로는 도메인을 포함한 전역 id 이다
     *          (`game/maps/<팩>/start.scene.xml`). 시작 맵만 필수이고, 나머지 경로 칸은 적지 않으면 "읽지 않음"(`isSet` false)이며 그 뜻은 칸마다 적었다.
     *          칸은 `<GameSettings>` 루트의 속성이고(`startMap="…"`), 이름은 필드 이름에서 앞의 `_` 를 뗀 것이다(`XMLFields`).
     *          `GameInstance` 가 읽은 뒤 게임 서비스로 등록하고 다국어와 입력 맵을 적용한다.
     *          씬 필드는 `GameSceneSubsystem::getFirstScene` 과 `getEntranceScene` 이 쓰고, 기본 세이브 슬롯은 슬롯 없이 부른 `SaveGameSubsystem::save` 이 쓴다.
     */
    REFLECT()
    struct SW_GAME_API GameSettings
    {
    public:
        REFLECT_BODY();

        PROPERTY( Required )
        DataPath _startMap; ///< 시작 맵 / 레벨 경로. 타이틀 씬 · 타이틀 다음 씬이 없을 때 처음 여는 씬이다

        PROPERTY()
        DataPath _titleScene; ///< 타이틀 씬. 없으면 처음 씬은 시작 맵이고 "타이틀로" 명령을 걸지 않는다

        PROPERTY()
        DataPath _entranceScene; ///< 타이틀 다음 씬. 없으면 시작 맵이다

        PROPERTY()
        string _defaultSaveSlot; ///< 기본 세이브 슬롯 이름(`save/slot0` - 슬롯 이름 없는 `SaveGameSubsystem::save` · `load`). 자리는 로컬 저장소가 정한다. 없으면 슬롯 없는 저장은 오류다

        PROPERTY()
        DataPath _localizationProject; ///< 로컬라이제이션 프로젝트(`*.locproject.xml`, 에셋 경로) — 원문 표 · 문화권 번역 표가 그 옆에 있다. 없으면 게임 문자열 표 없음

        PROPERTY( Required )
        string _defaultLanguage; ///< 기본 활성 언어

        PROPERTY( DefaultName )
        string _fallbackLanguage{ "en_us" }; ///< 대체(Fallback) 언어

        // 입력 맵 묶음(`<inputMap path>` 여러 줄)은 이 구조체의 칸이 아니다 — 쿠킹 · 패널도 게임 설정 없이 읽으므로 엔진의 `InputMapSourceList` 이 같은 파일에서 읽는다(`<Engine>` 과 같다).

        PROPERTY()
        DataPath _loadingScreen; ///< 씬을 비동기로 바꾸는 동안 띄우는 로딩 화면 문서(Loading 층 — `LoadingScreenSubsystem`). 기준은 팩의 gamesettings 이고 적지 않으면 로딩 화면 없음

        PROPERTY()
        DataPath _loadingTips; ///< 로딩 화면 팁 목록(`*.loadingtips.xml` — `<LoadingTips><Tip text="원문"/>…`). 글은 지역화 원문이고 현지화 프로젝트의 `assetRules` 로 수집한다. 적지 않으면 팁 없음(팁 위젯을 접는다)

        PROPERTY()
        DataPath _audioEvents; ///< 게임의 사운드 이벤트 라이브러리(`*.audioevents.xml`). `GameInstance` 가 `onInitialize` 앞에 올리고, 적었는데 못 읽으면 게임 초기화가 실패한다. 적지 않으면 이벤트 없음

        PROPERTY()
        string _onlineServerAddress; ///< 온라인 서비스 서버 `주소:포트`(`OnlineSessionSubsystem::connect`). 적지 않으면 온라인을 쓰지 않는 게임이다. 개발 구성은 `-gv_onlineServerAddress` 가 덮어쓴다

        PROPERTY()
        string _onlineHubServerID; ///< 매치를 마친 클라이언트가 돌아올 허브 서버의 접속 티켓 이름(서버 조립 `gameConnect` 의 `_serverName`). 접속한 허브가 없는 게임은 적지 않는다

        PROPERTY( Units = s )
        Duration _onlineHubReconnect{ Duration::zero() }; ///< 허브 서버에 다시 붙기를 기다리는 최대 초(잃은 허브 · 매치에서 돌아오는 길). 넘으면 서버의 월드를 떠난다. 0 이면 다시 붙지 않는다

        /** @brief 게임 서버 세션의 투표 추방 최소 표 수입니다(1 은 2 로 올린다 — `VoteKickState::kMinVoteFloor`). 0 이면 세션 추방 · 차단을 쓰지 않는다 */
        PROPERTY( Min = 0, Max = 32 )
        int32 _minSessionKickVote{ 0 };

        /** @brief 세션 하나가 드는 재입장 차단 계정의 상한입니다. 차면 오래된 것부터 지운다 */
        PROPERTY( Min = 1, Max = 64 )
        int32 _maxSessionKickBan{ 64 };

        PROPERTY()
        DataPath _onlineTrustFile; ///< 온라인 서버 인증서를 믿을 PEM 에셋(팩 안에서 읽는다 — `NetSecurity::createClientTLSContextFromAsset`). 비면 개발 구성만 개발 인증서를 못 박아 믿고 배포 구성은 연결 오류다

        PROPERTY()
        string _onlineGameBuild; ///< Hello 와 로그인에 싣는 게임 빌드 글(점으로 나눈 정수열). 온라인 서버를 적었으면 필수다

        PROPERTY()
        string _onlineRegion; ///< 매칭 · 라이브 이벤트를 청하는 지역(서버 온라인 설정의 `_region`). 적지 않은 게임은 그 요청을 내지 않는다

        PROPERTY()
        DataPath _onlineOfferCatalog; ///< 상점 화면의 상품(`*.offers.xml`, `OfferCatalog` — 서버 경제 키트와 같은 파일). 적지 않으면 온라인 상점이 없다

        PROPERTY()
        DataPath _onlineShopDocument; ///< 온라인 상점 화면 문서(`*.ui.xml`). 적지 않으면 온라인 상점 화면이 없다

        PROPERTY()
        string _onlineSoftCurrency; ///< 놀며 얻는 재화의 자산 id(경제 키트 통화 카탈로그). 우편 · 거래가 싣는다

        PROPERTY()
        string _onlineHardCurrency; ///< 사서 얻는 재화의 자산 id(경제 키트 통화 카탈로그)

        PROPERTY()
        string _onlineLeaderboard; ///< 게임의 대표 순위표 id(순위표 카탈로그). 적지 않으면 순위를 묻지 않는다

        PROPERTY( Min = 0, Max = 100 )
        int32 _onlineLeaderboardTopCount{ 0 }; ///< 그 순위표에서 받을 상위 줄 수

        static constexpr int32 kUnsetRetryLimit = -1; ///< `_onlineRequestRetryLimit` 를 적지 않았다

        PROPERTY( Max = 10 )
        int32 _onlineRequestRetryLimit{ kUnsetRetryLimit }; ///< 서버가 다시 하라고 답한 요청(kBusy · kRateLimited · 멱등 키 있는 kUnavailable)을 다시 보내는 최대 횟수(`OnlineRetryPolicy`). 온라인 서버를 적었으면 필수다 — 비면(-1) 연결하지 않는다

        // 텔레메트리 · 크래시 보고를 받을 곳(`TelemetryUploadSubsystem`). 운영자가 정하는 값이라 저장소의 팩은 적지 않는다 — 적지 않으면 동의해도 기계 밖으로 나가지 않는다.
        // 언리얼 `DefaultEngine.ini` 의 `[Analytics]` · `[CrashReportClient] DataRouterUrl` 자리다(기억에 의존).
        PROPERTY()
        string _telemetryUploadEndpoint; ///< 텔레메트리 스풀 파일을 POST 할 주소(`http://` · `https://`). 개발 구성은 `-gv_telemetryUploadEndpoint` 가 덮어쓴다(`IGameSettingsOverride`)

        PROPERTY()
        string _telemetryUploadKeyEnvironment; ///< 텔레메트리 API 키를 담은 환경 변수 이름. 비면 키 없이 보낸다. 적었는데 변수가 비면 업로드를 켜지 않는다(오류)

        PROPERTY()
        string _crashUploadEndpoint; ///< 크래시 보고 묶음을 multipart 로 POST 할 주소. 개발 구성은 `-gv_crashUploadEndpoint` 가 덮어쓴다

        PROPERTY()
        string _telemetryUploadTrustFile; ///< `https://` 끝점의 인증서를 믿을 CA 번들 PEM(프로젝트 루트 기준). `https://` 끝점이면 필수다

        PROPERTY()
        DataPath _statCatalog; ///< 플레이어 통계 · 업적 정의(`*.stats.xml`, `StatCatalog`). 적으면 `PlayerStatsSubsystem` 이 통계 → 업적 → 플랫폼 서비스를 잇는다. 적었는데 못 읽으면 게임 초기화가 실패한다. 적지 않으면 통계 없음

        PROPERTY()
        DataPath _contentRating; ///< 연령 등급의 공용 선언(`*.contentrules.xml`, `ContentRuleCatalog`). 적으면 `ContentRatingSubsystem` 이 규칙 · 지역 등급 · 정책을 여기서 읽는다. 적었는데 못 읽으면 게임 초기화가 실패한다. 적지 않으면 등급 없는 게임이다(막는 것이 없다)

        PROPERTY( Name = "gameFeatures" )
        vector<hashed_string> _listGameFeature{}; ///< 게임 범위에 켤 게임 기능 이름(`SW_GAME_FEATURE`, 적은 순서). 게임 인스턴스가 `onInitialize` 뒤 첫 씬 전에 켜 인스턴스 내내 둔다(언리얼 Game Features 의 늘 켜진 기능). 켜지 못하면 게임 초기화가 실패한다. 그 기능이 읽는 카탈로그는 이 파일의 데이터 항목에 경로가 있으면 선언된 것이다

        PROPERTY()
        DataPath _autosaveSettings; ///< 자동 저장 정책(`*.autosave.xml`). 적으면 `GameInstance` 가 `AutosaveController` 를 세워 게임 범위에 건다. 적었는데 못 읽으면 게임 초기화가 실패한다. 적지 않으면 자동 저장 없음

        /**
         * 필수 데이터를 이 게임 팩 밖에서 읽는 종류와 그 팩입니다 — `<RequiredData kind="items" pack="common"/>`, 종류 이름 → 팩 루트.
         * 자리는 그 팩의 매니페스트가 적은 줄이고(`GamePackDataUtil::tryMakeKindPath`), 그 팩은 이 게임이 싣는 팩 목록(`ContentPackList`)에 있어야 한다. 적지 않은 종류는 이 게임의 팩 목록에서 찾는다.
         * 여러 게임이 함께 쓰는 캐릭터 키트 데이터(아이템 · 외형)가 공용 팩에 있어서다.
         */
        map<string, string> _mapRequiredDataPack{};

        /** @brief 에셋 경로(XML)에서 팩 설정 테이블을 로드합니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID = {} );
        /** @brief `loadFromAsset` 의 XML 문자열 버전이며 테스트가 씁니다. 먼저 비우고 읽습니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName = {} );

    private:
        /**
         * @brief `<GameSettings>` 루트의 칸과 `<RequiredData>` 줄을 읽습니다(`GameDataXML::loadFromAsset`).
         * @details 다른 읽는 쪽의 원소(`<Engine>` · `<inputMap>`) 밖의 모르는 원소 · 속성, 빠진 `PROPERTY( Required )` 칸은 로드 오류다.
         */
        [[nodiscard]] bool loadRoot( const XMLCatalogRoot& root, ValidationContext& issues );
        /** @brief `<RequiredData kind pack/>` 한 줄을 `_mapRequiredDataPack` 에 더합니다. 같은 종류를 두 번 적으면 오류입니다. */
        [[nodiscard]] bool readRequiredData( const XMLNode& node, ValidationContext& issues );
    };

    // ------------------------------------------------------------------------------
    // 2) GamePack — 팩 루트 + GameSettings
    // ------------------------------------------------------------------------------
    /** @brief 게임 팩 하나입니다. Content 아래 팩 루트와 거기서 읽은 gamesettings 를 함께 듭니다(설정 파일의 뿌리 형식은 `GameSettings`). */
    REFLECT()
    struct SW_GAME_API GamePack
    {
    public:
        REFLECT_BODY();

        PROPERTY( Required )
        DataPath _packRoot; ///< Content 상대 팩 폴더 — `GameConfig::_packRoot` 를 그대로 받는다(문자열을 넣을 수 없다)

        PROPERTY()
        GameSettings _data{}; ///< 팩 매니페스트가 `gamesettings` 로 적은 테이블

        /**
         * @brief 필수 데이터 종류 @p kindLabel 의 에셋 id 를 @p outPath 에 만듭니다. 팩은 gamesettings 의 `<RequiredData kind pack>` 이 적은 팩(공용 `common` 등), 없으면 이 게임이 싣는 팩 목록입니다.
         * @details 게임 인스턴스의 필수 데이터(`GameInstance::loadRequiredData`)와 게임 기능의 카탈로그(`GameFeatureScope::registerCatalog`)가 같은 규칙을 쓴다. 다른 팩은 이 게임의 팩 목록(`ContentPackList`)에 있어야 한다.
         * @return 종류가 등록되지 않았거나, 매니페스트가 그 종류를 적지 않았거나, 다른 팩이 팩 목록에 없으면 그 이유입니다.
         */
        [[nodiscard]] expected<void> makeRequiredDataPath( string_view kindLabel, string& outPath ) const;
        /** @brief `makeRequiredDataPath` 와 같되, 이 게임의 팩 목록에서는 소유 @p owner(미니게임) 전용 줄을 먼저 봅니다(`GamePackDataUtil::tryMakeOwnedKindPath`). */
        [[nodiscard]] expected<void> makeOwnedDataPath( string_view owner, string_view kindLabel, string& outPath ) const;
        /** @brief 이 팩 매니페스트가 적은 gamesettings 의 에셋 id 를 @p outPath 에 만듭니다. */
        [[nodiscard]] expected<void> makeSettingsPath( string& outPath ) const;

        /** @brief 이 팩의 gamesettings(`makeSettingsPath`)를 읽습니다. 매니페스트에 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool load();
    };
} // namespace sw

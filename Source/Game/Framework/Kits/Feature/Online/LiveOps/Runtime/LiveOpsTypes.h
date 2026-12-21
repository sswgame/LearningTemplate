/**
 * @file LiveOpsTypes.h
 * @brief 라이브 운영 키트의 타입입니다. 결과, 반복, 이벤트 정의, 클라이언트가 받는 열린 이벤트를 정의합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 라이브 운영 요청의 업무 결과입니다. 와이어 값이므로 순서를 바꾸지 않고 새 값은 끝에만 추가합니다.
     * @details 공통 범주(범위 밖 요청 · 일시 장애 · 버전)는 여기 두지 않고 `OnlineError` 로 온다(`OnlineResult::_errorCode`).
     *          옛 `RateLimited` · `UnknownProvider` 는 내는 곳이 없어 지웠다(푸시 도배 제한은 보내기 쪽에서 세고, 모르는 제공자의 기기도 저장한다 — 다른 빌드의 서버가 보낸다).
     */
    ENUM()
    enum class LiveOpsResult : uint8
    {
        Ok = 0,
        Count
    };

    /** @brief 서버 로직의 결과입니다. 업무 결과(`LiveOpsResult`) 또는 공통 범주(`OnlineError` — 없는 이벤트 · 기기는 `kNotFound`, 범위 밖 요청 · 일시 장애)입니다. */
    using LiveOpsServiceResult = OnlineServiceResult<LiveOpsResult>;
    /** @brief 변경 요청 · 기기 등록과 해지 요청의 완료입니다(라이브 운영 로직과 푸시 발송기가 함께 낸다). */
    using LiveOpsCompletion = OnlineServiceCompletion<LiveOpsResult>;
} // namespace sw

namespace sw
{
    /** @brief 이벤트의 반복 방식입니다. 와이어 값입니다. */
    ENUM()
    enum class LiveEventRecurrence : uint8
    {
        Once = 0,
        Daily,
        Weekly,
        Count
    };
} // namespace sw

namespace sw
{
    /** @brief 이벤트 매개변수 한 줄입니다. 값이 '@' 로 시작하면 원격 설정 키이며 서버가 해석해 줍니다. 상한은 `LiveOpsLimit` 와 같은 값입니다. */
    REFLECT()
    struct LiveEventParameter
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LiveOpsLimit::kMaxParameterKey )
        string _key{}; ///< `[0-9a-z_.]` 형식이며 32바이트 이하이다
        PROPERTY( MaxCount = LiveOpsLimit::kMaxParameterValue )
        string _value{}; ///< 128바이트 이하이다
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 이벤트 정의 하나입니다. 운영이 쓰며 영속합니다.
     * @details 저장소 레코드(라이브 운영 서비스의 이벤트 표 `liveops_event`)는 자기 기술형이라 이 `PROPERTY` 목록이 레코드 형식입니다. 와이어에는 싣지 않습니다.
     *          지역 목록(`vector<string>`)이 있어 레이아웃 스키마는 없습니다.
     */
    REFLECT()
    struct SW_KIT_API LiveEventDef
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LiveOpsLimit::kMaxParameterCount )
        vector<LiveEventParameter> _listParameter{}; ///< 16개 이하이다
        PROPERTY( MaxCount = LiveOpsLimit::kMaxRegionCount )
        vector<string> _listRegion{}; ///< 비면 모든 지역에 열린다. 16개 이하이며 이름은 `ServerRecord::kMaxNameSize` 바이트 이하이다
        PROPERTY( MaxCount = LiveOpsLimit::kMaxIDSize )
        string _eventID{}; ///< `[0-9a-z_.]` 형식이며 48바이트 이하이다. 저장소 키로 쓴다
        PROPERTY( MaxCount = LiveOpsLimit::kMaxKindSize )
        string _kind{}; ///< 게임이 해석하는 종류 코드이다(예: "xp_boost", "shop_sale")
        PROPERTY( Name = "_startMs" )
        UnixMilliseconds _start{};
        PROPERTY( Name = "_endMs" )
        UnixMilliseconds _end{}; ///< 구간은 반열림 [시작, 끝)이다
        PROPERTY( Units = ms )
        Duration _activeDuration{}; ///< 반복 회차 하나의 길이이다. Once 는 쓰지 않는다
        PROPERTY()
        int32 _activeMinuteOfDay{ 0 }; ///< 반복 회차의 시작 시각이다. UTC 기준 0~1439분이다
        PROPERTY()
        int32 _activeDayOfWeek{ 0 }; ///< Weekly 일 때의 요일이다. 0이 월요일이다
        PROPERTY()
        int32 _rolloutBasisPoints{ 10000 };
        PROPERTY()
        uint32 _minBuildVersion{ 0 };
        PROPERTY()
        LiveEventRecurrence _recurrence{ LiveEventRecurrence::Once };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bClientVisible{ SW_TRUE };
        /// 이 빌드가 모르는 칸(배포 중 새 빌드가 더한 칸)이다. PROPERTY 가 아니다 — 영속 읽기가 담고 쓰기가 그대로 싣는다(`ServiceRecordUtil`).
        ServiceRecordUnknownFields _unknownProperties{};
    };
} // namespace sw

namespace sw
{
    /** @brief 클라이언트가 받는 열린 이벤트입니다. 매개변수는 원격 설정까지 해석한 값입니다. 응답(`LiveOpsStateReply`)에 스키마 결합형으로 실립니다. */
    REFLECT()
    struct LiveEventState
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LiveOpsLimit::kMaxParameterCount )
        vector<LiveEventParameter> _listParameter{}; ///< 상한은 `LiveOpsLimit::kMaxParameterCount` 와 같다
        PROPERTY( MaxCount = LiveOpsLimit::kMaxIDSize )
        string _eventID{}; ///< 상한은 `LiveOpsLimit::kMaxIDSize` 와 같다
        PROPERTY( MaxCount = LiveOpsLimit::kMaxKindSize )
        string _kind{}; ///< 상한은 `LiveOpsLimit::kMaxKindSize` 와 같다
        PROPERTY( Name = "_windowEndMs" )
        UnixMilliseconds _windowEnd{}; ///< 이번 회차(또는 기간)의 끝이다. 화면의 "남은 시간" 에 쓴다
    };
} // namespace sw

namespace sw
{
    /** @brief 푸시 알림 하나입니다. 문구는 로컬라이제이션 키와 인자로 이루어지며, 제공자가 키와 인자를 지원하면 그대로 보내고 아니면 게임이 풀어서 넣습니다. */
    struct PushNotificationMessage
    {
        static constexpr int32 kArgumentCount = 4;

        string _titleKey{};
        string _bodyKey{};
        string _deepLink{};                    ///< 앱이 열 화면이다(예: "mailbox", "event/halloween")
        string _arrArgument[kArgumentCount]{}; ///< 본문에 들어갈 인자이다
        int32  _badgeCount{ -1 };              ///< -1이면 배지를 건드리지 않는다

        /** @brief 문구(제목 · 본문 키)가 있어 보이는 알림이면 true 입니다. 없으면 조용한 알림(데이터만)입니다. */
        bool hasAlert() const { return _titleKey.empty() == false || _bodyKey.empty() == false; }
        /** @brief 앞쪽에서 비지 않은 인자 수입니다(첫 빈 인자에서 멈춘다). */
        int32 countArguments() const
        {
            int32 count = 0;
            while ( count < kArgumentCount && _arrArgument[count].empty() == false )
            {
                ++count;
            }
            return count;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 기기 등록 하나입니다. 클라이언트가 OS 에서 받은 토큰을 담습니다.
     * @details 등록 요청 본문(B)과 저장소의 기기 레코드(A, 기기 표 `liveops_device`)가 같은 선언을 씁니다. 상한은 `PushLimit` 와 같은 값입니다.
     */
    REFLECT()
    struct SW_KIT_API PushDeviceRegistration
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = PushLimit::kMaxProviderIDSize )
        string _providerID{}; ///< `[0-9a-z_]` 형식이며 16바이트 이하이다(예: "fake", "apns", "fcm")
        PROPERTY( MaxCount = PushLimit::kMaxTokenSize )
        string _token{}; ///< 256바이트 이하이다. 값으로만 두며 저장소 키는 토큰 해시를 쓴다
        PROPERTY( MaxCount = PushLimit::kMaxLocaleSize )
        string _locale{}; ///< 언어 코드이다(예: "ko-KR")
        PROPERTY()
        UnixMilliseconds _registeredMs{}; ///< 서버가 등록 시각으로 덮어쓴다
        /// 이 빌드가 모르는 칸(배포 중 새 빌드가 더한 칸)이다. PROPERTY 가 아니다 — 영속 읽기가 담고 쓰기가 그대로 싣는다(`ServiceRecordUtil`).
        ServiceRecordUnknownFields _unknownProperties{};
    };
} // namespace sw

namespace sw
{
    /** @brief 푸시의 상한과 백오프 값입니다. */
    struct PushLimit
    {
        static constexpr int32 kMaxProviderIDSize   = 16;
        static constexpr int32 kMaxTokenSize        = 256;
        static constexpr int32 kMaxLocaleSize       = 16;
        static constexpr int32 kMaxDevicePerAccount = 10; ///< 계정의 기기 레코드를 한 번에 읽는 수의 위 끝이다. 등록할 수 있는 수는 서버 설정 `_pushMaxDevicePerAccount` 가 이 안에서 정한다

        /** @brief 제공자 id 규칙(`[0-9a-z_]`, 1~16바이트)에 맞으면 true 입니다. */
        SW_KIT_API static bool isValidProviderID( string_view providerID );
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 라이브 이벤트 시작 푸시의 약속입니다(OnlineKits G5). 서버와 앱이 같은 이름을 씁니다.
     * @details 이벤트 매개변수에 `push.title` · `push.body`(현지화 키, 원격 설정 `@키` 가능)가 있으면 이벤트가 열릴 때 지역 토픽으로 한 번 보낸다. `push.link` 는 앱이 열 화면이다.
     *          토픽은 지역마다 `liveops.<지역>`, 지역 제한이 없는 이벤트는 `liveops.all` 이다 — 앱이 자기 지역의 토픽을 구독한다. 문구는 현지화 키라 기기가 자기 언어로 풀어서
     *          언어 토픽은 따로 두지 않는다. 계정마다 보내지 않으므로 계정 도배 제한은 적용하지 않는다.
     */
    struct LiveOpsPush
    {
        static constexpr const utf8* kTitleParameter = "push.title";
        static constexpr const utf8* kBodyParameter  = "push.body";
        static constexpr const utf8* kLinkParameter  = "push.link";
        static constexpr const utf8* kAllTopic       = "liveops.all";
        static constexpr const utf8* kTopicPrefix    = "liveops.";
        static constexpr Duration    kStartGrace     = Duration::fromSeconds( 600 ); ///< 열린 지 이만큼 안에 처음 본 이벤트만 시작으로 알린다(서버가 다시 떠서 옛 이벤트를 다시 알리지 않는다)

        static string makeRegionTopic( string_view region )
        {
            StringBuilder<constant::buffer::kMax128> topic;
            topic.appendFormat( "%#%#", kTopicPrefix, region );
            return topic.toString();
        }
    };
} // namespace sw

namespace sw
{
    /** @brief 라이브 운영의 상한 값들입니다. */
    struct LiveOpsLimit
    {
        static constexpr int32 kMaxIDSize         = 48;
        static constexpr int32 kMaxKindSize       = 32;
        static constexpr int32 kMaxParameterCount = 16;
        static constexpr int32 kMaxParameterKey   = 32;
        static constexpr int32 kMaxParameterValue = 128;
        static constexpr int32 kMaxRegionCount    = 16;
        static constexpr int32 kMaxEventCount     = 256;

        /** @brief 이벤트 id 와 매개변수 키 규칙(`[0-9a-z_.]`, 1~@p maxSize 바이트)에 맞으면 true 입니다. */
        SW_KIT_API static bool isValidKey( string_view key, int32 maxSize );
    };
} // namespace sw

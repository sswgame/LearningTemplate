/**
 * @file ChannelSettings.h
 * @brief 게임 채널의 설정과 와이어 타입입니다. 채널은 이 서버 프로세스 안의 논리 구역이며 배정 · 판정은 서버가 정본입니다.
 * @details shortcut: 채널은 이 프로세스가 가진 것뿐이다. 채널이 프로세스를 넘게 되면 좌석을 캐시 저장소로 옮긴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 채널 요청의 업무 결과입니다. */
    ENUM()
    enum class ChannelResult : uint8
    {
        Ok = 0,
        Queued,          ///< 가득 차서 대기열에 섰다
        UnknownChannel,  ///< 설정에 없는 채널이다
        Full,            ///< 대기열도 가득 찼다
        Banned,          ///< 입장 금지(제재 · 추방 직후)다
        ConditionNotMet, ///< 입장 조건(통계)을 못 채웠다
        Closed,          ///< 점검으로 닫혔다
        NotAllowed,      ///< 운영자 권한 밖이다
        NotInChannel,    ///< 대상이나 요청자가 그 채널에 없다
        QueueTimedOut,   ///< 대기 시한(`_queueTimeout`)이 지나 대기열에서 뺐다
        Count,
    };

    /** @brief 운영자가 자기 채널에서 할 수 있는 조치입니다. */
    ENUM()
    enum class ChannelModerateAction : uint8
    {
        Kick = 0,
        Mute,
        Count,
    };

    /** @brief 채널이 얼마나 붐비는지입니다. 서버가 설정의 비율(`_busyPercent` · `_crowdedPercent`)로 정하고 화면은 열거자의 이름을 보입니다. */
    ENUM()
    enum class ChannelCrowdLevel : uint8
    {
        Smooth  ENUMERATOR( DisplayName = "smooth" ) = 0,
        Normal  ENUMERATOR( DisplayName = "normal" ),
        Crowded ENUMERATOR( DisplayName = "crowded" ), ///< 자동 배정이 건너뛴다
        Count,
    };

    /** @brief 채널 하나의 규칙입니다. */
    REFLECT()
    struct SW_KIT_API ChannelDef
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, Max = 100000 )
        uint32 _number{ 0 };
        PROPERTY( Required )
        string _nameKey{}; ///< 채널 이름의 로컬라이제이션 키
        PROPERTY( Required, Min = 1, Max = 100000 )
        int32 _capacity{ 0 };
        PROPERTY( Required, Min = 1, Max = 1000 )
        int32 _experiencePercent{ 0 };
        PROPERTY()
        string _requiredStat{}; ///< 비면 조건 없음. 순위표 통계 이름
        PROPERTY()
        int64 _requiredStatValue{ 0 };
        PROPERTY()
        bool _bPlayerKill{ false }; ///< 이 채널 안의 사람끼리 피해를 줄 수 있다
        PROPERTY( Min = 0, Max = 1000 )
        int32 _eventExperiencePercent{ 0 };
        PROPERTY()
        string _experienceEvent{}; ///< 라이브 이벤트 id. 열린 동안 경험치 배율에 `_eventExperiencePercent` 를 곱한다
    };

    /** @brief 채널 묶음의 서버 설정입니다. 채널 목록이 비면 채널 기능이 꺼집니다. */
    REFLECT()
    struct SW_KIT_API ChannelSettings
    {
        REFLECT_BODY();
        static constexpr int32 kMaxChannelCount = 32;

        PROPERTY( MaxCount = kMaxChannelCount )
        vector<ChannelDef> _listChannel{};
        PROPERTY( Min = 0, Max = 100 )
        int32 _busyPercent{ 0 };
        PROPERTY( Min = 0, Max = 100 )
        int32 _crowdedPercent{ 0 };
        PROPERTY( Min = 0, Max = 100000 )
        int32 _queueCapacity{ 0 }; ///< 채널마다 대기할 수 있는 인원
        PROPERTY( Units = ms )
        Duration _queueTimeout{};
        PROPERTY( Units = ms )
        Duration _queueReportInterval{}; ///< 앞사람이 빠져 당겨진 순번을 모아 알리는 주기. 빠질 때마다 줄 전체에 보내지 않는다
        PROPERTY( Units = ms )
        Duration _operatorMaxMute{}; ///< 채널 운영자가 걸 수 있는 채팅 금지의 상한
        PROPERTY( Units = ms )
        Duration _kickBanDuration{}; ///< 추방 뒤 그 채널에 다시 못 들어오는 시간
        PROPERTY( Units = ms )
        Duration _sanctionRecheck{}; ///< 들어와 있는 계정의 제재를 다시 읽는 주기
    };

    /** @brief 채널 목록의 항목입니다. */
    REFLECT()
    struct ChannelEntry
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = 64 )
        string _nameKey{};
        PROPERTY()
        uint32 _number{ 0 };
        PROPERTY()
        int32 _memberCount{ 0 };
        PROPERTY()
        int32 _capacity{ 0 };
        PROPERTY()
        int32 _experiencePercent{ 0 };
        PROPERTY()
        ChannelCrowdLevel _crowdLevel{ ChannelCrowdLevel::Smooth };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bOpen{ SW_TRUE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bPlayerKill{ SW_FALSE };

        /** @brief 이 채널로 옮길 수 있는지(열려 있고 지금 채널이 아니다). 가득 찬 채널은 대기열에 서므로 막지 않습니다. */
        bool canEnterFrom( uint32 currentNumber ) const { return _bOpen == SW_TRUE && _number != currentNumber; }
    };

    /** @brief `EnterChannel` 의 요청입니다. */
    REFLECT()
    struct ChannelRequest
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _number{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bAutoAssign{ SW_FALSE }; ///< 로그인 뒤 자동 배정이다. 그 사이 플레이어가 고른 채널이 있으면 옮기지 않는다
    };

    /** @brief `ListChannels` 의 응답입니다. */
    REFLECT()
    struct ChannelListReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ChannelSettings::kMaxChannelCount )
        vector<ChannelEntry> _listChannel{};
        PROPERTY()
        uint32 _currentNumber{ 0 }; ///< 0 이면 채널에 없다
    };

    /**
     * @brief 이동 · 조치의 응답이자 좌석 · 대기가 바뀌었다는 알림의 본문입니다.
     * @details 결과가 무엇이든 자리와 대기는 그 계정의 지금 상태 전부다. 받는 쪽은 그대로 덮으므로 알림의 순서 · 종류를 따질 필요가 없다.
     */
    REFLECT()
    struct SW_KIT_API ChannelReply
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< push 중계(`OnlinePushRelay`)의 의미 버전
        PROPERTY()
        uint32 _number{ 0 }; ///< 지금 앉은 채널(0 이면 없음)
        PROPERTY()
        uint32 _queuedNumber{ 0 }; ///< 기다리는 채널(0 이면 대기가 아니다)
        PROPERTY()
        int32 _queuePosition{ 0 }; ///< 대기 순번(1 부터). 대기가 아니면 0
        PROPERTY()
        ChannelResult _channelResult{ ChannelResult::UnknownChannel }; ///< `_result` 로 적으면 호출 지표가 `ServerDirectoryResult` 이름으로 읽는다
    };

    /** @brief 운영자 조치 요청입니다. */
    REFLECT()
    struct ChannelModerateRequest
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _targetID{ 0 };
        PROPERTY()
        uint32 _number{ 0 };
        PROPERTY( Min = 0, Max = 86400 )
        int32 _lengthSeconds{ 0 }; ///< 채팅 금지 길이(Mute)
        PROPERTY( MaxCount = 200 )
        string _memo{};
        PROPERTY()
        ChannelModerateAction _action{ ChannelModerateAction::Kick };
    };
} // namespace sw

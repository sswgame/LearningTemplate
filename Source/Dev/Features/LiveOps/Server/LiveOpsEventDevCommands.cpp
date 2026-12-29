/**
 * @file LiveOpsEventDevCommands.cpp
 * @brief 전용 서버 콘솔에서 라이브 이벤트를 여는 개발 명령(`liveops.openevent`)과 점검 · 공지를 올리고 내리는 명령(`liveops.maintenance` · `liveops.announce`)입니다. 월드 보스 · 채널 경험치 · 점검 시나리오의 실행기가 씁니다.
 * @details 운영의 일정 · 점검 · 공지는 GM 키트(역할 · 감사 기록)가 올립니다. 이 명령은 개발 기능 DLL(`DevFeature_Server_LiveOps`)에만 있어 배포 서버에는 없습니다.
 */
#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Module/IServerKitLocator.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventControl.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IServerDirectoryControl.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        using LiveOpsEventDevKits = ServerKitDependencies<ServerKitRequired<>, ServerKitOptional<ILiveEventControl, IServerDirectoryControl>>;

        /** @brief 개발 서버 콘솔의 쓰기를 허락하는 가드입니다. 배포 구성에는 이 DLL 이 없다. */
        class DevOperatorGuard final : public IServiceWriteGuard
        {
        public:
            ServiceStoreResult validateAllowed( IServiceStoreConnection& /*connection*/ ) const override { return ServiceStoreResult::Ok; }
        };

        struct LiveOpsEventDevCommandsInternal
        {
            static constexpr int32  kMaxMinutes      = 1440;
            static constexpr uint64 kDevInstigatorID = 0; ///< 감사 기록에서 사람 계정이 아닌 개발 콘솔
            static constexpr uint64 kAnnouncementID  = 1; ///< 개발 명령은 공지 하나를 덮어쓴다

            static ServiceOperator makeOperator() { return ServiceOperator{ kDevInstigatorID, make_shared<DevOperatorGuard>() }; }

            static IServerDirectoryControl* findServiceControl()
            {
                const optional<LiveOpsEventDevKits> kits = LiveOpsEventDevKits::resolve( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
                return kits.has_value() ? kits->find<IServerDirectoryControl>() : nullptr;
            }

            static DevCommandResult runMaintenance( const vector<string>& listArgument )
            {
                IServerDirectoryControl* const pControl = findServiceControl();
                if ( pControl == nullptr )
                    return DevCommandFailure::make( "liveops.maintenance: needs a dedicated server with the server directory kit" );
                const UnixMilliseconds now = DeterministicRunUtil::nowUnixMilliseconds();
                if ( listArgument[0] == "off" && listArgument.size() == 2 )
                {
                    pControl->clearMaintenance( listArgument[1], makeOperator(), "dev", now, ServiceControlCompletion::kUntrackedRequest );
                    return DevCommandReply::ok( "liveops.maintenance: queued" );
                }
                int32      minutes  = 0;
                const bool bOnShape = listArgument[0] == "on" && listArgument.size() == 3;
                if ( bOnShape == false || DevCommandRegistrySubsystem::readIntArgument( listArgument[2], 1, kMaxMinutes, minutes ) == false )
                    return DevCommandFailure::invalidArguments();
                ServerDirectoryMaintenanceChange change;
                change._scope = listArgument[1];
                change._start = now;
                change._end   = now + Duration::fromSeconds( static_cast<int64>( minutes ) * constant::time::kSecondsPerMinute );
                pControl->setMaintenance( change, makeOperator(), "dev", now, ServiceControlCompletion::kUntrackedRequest );
                return DevCommandReply::ok( "liveops.maintenance: queued" );
            }

            static DevCommandResult runAnnounce( const vector<string>& listArgument )
            {
                IServerDirectoryControl* const pControl = findServiceControl();
                if ( pControl == nullptr )
                    return DevCommandFailure::make( "liveops.announce: needs a dedicated server with the server directory kit" );
                const UnixMilliseconds now = DeterministicRunUtil::nowUnixMilliseconds();
                if ( listArgument[0] == "off" )
                {
                    pControl->removeAnnouncement( kAnnouncementID, makeOperator(), now, ServiceControlCompletion::kUntrackedRequest );
                    return DevCommandReply::ok( "liveops.announce: queued" );
                }
                ServerDirectoryAnnouncementChange change;
                change._announcementID = kAnnouncementID;
                change._text           = listArgument[0];
                change._bLiteralText   = SW_TRUE;
                change._start          = now;
                pControl->postAnnouncement( change, makeOperator(), now, ServiceControlCompletion::kUntrackedRequest );
                return DevCommandReply::ok( "liveops.announce: queued" );
            }

            static DevCommandResult runOpenEvent( const vector<string>& listArgument )
            {
                const optional<LiveOpsEventDevKits> kits     = LiveOpsEventDevKits::resolve( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
                ILiveEventControl* const            pControl = kits.has_value() ? kits->find<ILiveEventControl>() : nullptr;
                if ( pControl == nullptr )
                    return DevCommandFailure::make( "liveops.openevent: needs a dedicated server with the live-ops kit" );
                int32 minutes = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, kMaxMinutes, minutes ) == false )
                    return DevCommandFailure::invalidArguments();
                const UnixMilliseconds                   now = DeterministicRunUtil::nowUnixMilliseconds();
                StringBuilder<constant::buffer::kMax512> json;
                // id 는 라이브 운영 키트가 검사한다 — 규칙 밖 글자(따옴표 포함)는 정의가 거절된다
                json.appendFormat( "{\"_eventID\":\"%#\",\"_type\":\"%#\",\"_startMs\":%#,\"_endMs\":%#}", listArgument[0].c_str(), listArgument[0].c_str(),
                                   ( now - Duration::fromSeconds( 1 ) ).count(), ( now + Duration::fromSeconds( static_cast<int64>( minutes ) * constant::time::kSecondsPerMinute ) ).count() );
                pControl->setEventJSON( json.view(), makeOperator(), "dev", now, ServiceControlCompletion::kUntrackedRequest );
                return DevCommandReply::ok( "liveops.openevent: queued" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( LiveOpsOpenEvent, "liveops.openevent", "liveops.openevent <event id> <minutes>", "Open a live event in the dedicated server's store (development)", &LiveOpsEventDevCommandsInternal::runOpenEvent );
    SW_DEV_COMMAND( LiveOpsMaintenance, "liveops.maintenance", "liveops.maintenance on <all|server type|channel-number> <minutes> | off <scope>",
                    "Start or end a maintenance window in the dedicated server's store (development)", &LiveOpsEventDevCommandsInternal::runMaintenance );
    SW_DEV_COMMAND( LiveOpsAnnounce, "liveops.announce", "liveops.announce <text> | off", "Post or remove the development announcement in the dedicated server's store",
                    &LiveOpsEventDevCommandsInternal::runAnnounce );
} // namespace sw

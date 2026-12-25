/**
 * @file LiveOpsEventDevCommands.cpp
 * @brief 전용 서버 콘솔에서 라이브 이벤트를 여는 개발 명령(`liveops.openevent`)입니다. 월드 보스 · 채널 경험치 시나리오의 실행기가 씁니다.
 * @details 운영의 일정은 GM 키트(라이브 이벤트 편집, 역할 · 감사 기록)가 올립니다. 이 명령은 개발 기능 DLL(`DevFeature_Server_LiveOps`)에만 있어 배포 서버에는 없습니다.
 */
#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/WallClock.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Module/IServerKitLocator.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventControl.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        using LiveOpsEventDevKits = ServerKitDependencies<ServerKitRequired<>, ServerKitOptional<ILiveEventControl>>;

        /** @brief 개발 서버 콘솔의 쓰기를 허락하는 가드입니다. 배포 구성에는 이 DLL 이 없다. */
        class DevLiveEventGuard final : public IServiceWriteGuard
        {
        public:
            ServiceStoreResult validateAllowed( IServiceStoreConnection& /*connection*/ ) const override { return ServiceStoreResult::Ok; }
        };

        struct LiveOpsEventDevCommandsInternal
        {
            static constexpr int32  kMaxMinutes       = 1440;
            static constexpr uint64 kDevInstigatorID  = 0; ///< 감사 기록에서 사람 계정이 아닌 개발 콘솔
            static constexpr uint64 kUntrackedRequest = 0; ///< 완료를 기다리는 쪽이 없는 요청 태그

            static DevCommandResult runOpenEvent( const vector<string>& listArgument )
            {
                const optional<LiveOpsEventDevKits> kits     = LiveOpsEventDevKits::resolve( game::findSubsystem<IServerKitLocator>() );
                ILiveEventControl* const            pControl = kits.has_value() ? kits->find<ILiveEventControl>() : nullptr;
                if ( pControl == nullptr )
                    return DevCommandFailure::make( "liveops.openevent: needs a dedicated server with the live-ops kit" );
                int32 minutes = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, kMaxMinutes, minutes ) == false )
                    return DevCommandFailure::invalidArguments();
                const UnixMilliseconds                   now = WallClock::nowUnixMilliseconds();
                StringBuilder<constant::buffer::kMax512> json;
                // id 는 라이브 운영 키트가 검사한다 — 규칙 밖 글자(따옴표 포함)는 정의가 거절된다
                json.appendFormat( "{\"_eventID\":\"%#\",\"_kind\":\"%#\",\"_startMs\":%#,\"_endMs\":%#}", listArgument[0].c_str(), listArgument[0].c_str(),
                                   ( now - Duration::fromSeconds( 1 ) ).count(), ( now + Duration::fromSeconds( static_cast<int64>( minutes ) * constant::time::kSecondsPerMinute ) ).count() );
                pControl->setEventJSON( json.view(), ServiceOperator{ kDevInstigatorID, make_shared<DevLiveEventGuard>() }, "dev", now, kUntrackedRequest );
                return DevCommandReply::ok( "liveops.openevent: queued" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( LiveOpsOpenEvent, "liveops.openevent", "liveops.openevent <event id> <minutes>", "Open a live event in the dedicated server's store (development)", &LiveOpsEventDevCommandsInternal::runOpenEvent );
} // namespace sw

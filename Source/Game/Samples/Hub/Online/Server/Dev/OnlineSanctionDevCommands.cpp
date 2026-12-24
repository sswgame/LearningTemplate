/**
 * @file OnlineSanctionDevCommands.cpp
 * @brief 전용 서버 콘솔에서 계정을 정지하는 개발 명령(`hub.online.suspend`)입니다. 이의 신청 시나리오의 실행기가 씁니다.
 * @details 운영의 정지는 GM 키트(`AdminMethod::SetSanction`, 역할 · 감사 기록)가 겁니다. 이 명령은 `Server/Dev/` 라 클라이언트 · 배포 구성에는 없습니다.
 */
#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Module/IServerKitLocator.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanction.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

namespace sw
{
    namespace
    {
        /** @brief 정지를 쓸 때 받는 서버 키트 인터페이스 형식 목록입니다. */
        using OnlineSanctionKits = ServerKitDependencies<ServerKitRequired<ServiceStore, IAccountNameIndex>, ServerKitOptional<>>;

        /**
         * @class OnlineSuspendJob
         * @brief 표시 이름의 계정에 영구 정지(`Suspend`) 하나를 저장소 스레드에서 쓰는 작업입니다.
         */
        class OnlineSuspendJob final : public ServiceStoreJob
        {
        public:
            OnlineSuspendJob( const IAccountNameIndex& nameIndex, string_view displayName )
                : _displayName{ displayName }
                , _pNameIndex{ &nameIndex }
                , _bSuspended{ SW_FALSE }
            {
            }

            void complete() override
            {
                if ( _bSuspended )
                    SW_LOG_INFO_ID( "Hub.OnlineSuspended", "[Hub] account '%#' is suspended", _displayName.c_str() );
                else if ( isCancelled() == false ) // 종료 중 취소는 오류가 아니다
                    SW_LOG_ERROR_ID( "Hub.OnlineSuspendFailed", "[Hub] account '%#' could not be suspended (no such account or the store failed)", _displayName.c_str() );
            }

        private:
            void run( ServiceReadSetConnection& connection ) override
            {
                AccountIdentity identity;
                if ( _pNameIndex->readIdentityByDisplayName( connection, _displayName, identity ) != ServiceStoreResult::Ok )
                    return;
                ServiceSanctionState state;
                if ( ServiceSanction::readState( connection, identity._accountID, state ) != ServiceStoreResult::Ok )
                    return;
                state._arrUntil[ServiceSanctionKind::Suspend] = ServiceSanctionState::kPermanent;
                state._reasonCode                             = "dev.suspend";
                ServiceTransaction transaction;
                ServiceSanction::stageWrite( transaction, identity._accountID, state );
                _bSuspended = ServiceCommitRunner::commitOnce( connection, transaction ) == ServiceStoreResult::Ok ? SW_TRUE : SW_FALSE;
            }

        private:
            string                   _displayName;
            const IAccountNameIndex* _pNameIndex;
            uint8                    _bSuspended : 1;
        };

        /** @brief 개발 명령 `hub.online.suspend` 입니다. */
        struct OnlineSanctionInternal
        {
            static DevCommandResult runSuspend( const vector<string>& listArgument )
            {
                const optional<OnlineSanctionKits> kits = OnlineSanctionKits::resolve( game::findSubsystem<IServerKitLocator>() );
                if ( kits.has_value() == false )
                    return DevCommandFailure::make( "hub.online.suspend: needs a dedicated server with the account kit" );
                kits->get<ServiceStore>().submit( make_unique<OnlineSuspendJob>( kits->get<IAccountNameIndex>(), listArgument[0] ) );
                return DevCommandReply::ok( "hub.online.suspend: queued" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( HubOnlineSuspend, "hub.online.suspend", "hub.online.suspend <display name>", "Suspend an account in the dedicated server's store (development)", &OnlineSanctionInternal::runSuspend );
} // namespace sw

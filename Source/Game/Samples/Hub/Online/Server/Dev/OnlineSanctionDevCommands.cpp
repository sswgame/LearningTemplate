/**
 * @file OnlineSanctionDevCommands.cpp
 * @brief 전용 서버 콘솔에서 계정을 정지하고(`hub.online.suspend`) 채널 운영자를 지정하는(`hub.online.channeloperator`) 개발 명령입니다. 이의 신청 · 채널 시나리오의 실행기가 씁니다.
 * @details 운영의 정지는 GM 키트(`AdminSetSanctionMethod`, 역할 · 감사 기록)가 겁니다. 이 명령은 `Server/Dev/` 라 클라이언트 · 배포 구성에는 없습니다.
 */
#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Module/IServerKitLocator.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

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
                if ( ServiceSanctionStore::readState( connection, identity._accountID, state ) != ServiceStoreResult::Ok )
                    return;
                state._arrUntilByType[ServiceSanctionType::Suspend] = ServiceSanctionState::kPermanent;
                state._reasonCode                                   = "dev.suspend";
                ServiceTransaction transaction;
                ServiceSanctionStore::stageWrite( transaction, identity._accountID, state );
                _bSuspended = ServiceCommitRunner::commitOnce( connection, transaction ) == ServiceStoreResult::Ok ? SW_TRUE : SW_FALSE;
            }

        private:
            string                   _displayName;
            const IAccountNameIndex* _pNameIndex;
            uint8                    _bSuspended : 1;
        };

        /**
         * @class OnlineChannelOperatorJob
         * @brief 표시 이름의 계정을 채널 운영자로 지정하고, 시험 대상 계정의 id 를 로그에 남기는 작업입니다.
         */
        class OnlineChannelOperatorJob final : public ServiceStoreJob
        {
        public:
            OnlineChannelOperatorJob( const IAccountNameIndex& nameIndex, string_view operatorName, string_view targetName, uint32 channelNumber )
                : _operatorName{ operatorName }
                , _targetName{ targetName }
                , _pNameIndex{ &nameIndex }
                , _targetID{ 0 }
                , _channelNumber{ channelNumber }
                , _bAssigned{ SW_FALSE }
            {
            }

            void complete() override
            {
                if ( _bAssigned )
                    SW_LOG_INFO_ID( "Hub.OnlineChannelOperator", "[Hub] '%#' operates channel %#, target id %#", _operatorName.c_str(), _channelNumber, ServiceKeyUtil::makeHex64( _targetID ).c_str() );
                else if ( isCancelled() == false )
                    SW_LOG_ERROR_ID( "Hub.OnlineChannelOperatorFailed", "[Hub] '%#' could not be made a channel operator (no such account or the store failed)", _operatorName.c_str() );
            }

        private:
            void run( ServiceReadSetConnection& connection ) override
            {
                AccountIdentity instigator;
                AccountIdentity target;
                if ( _pNameIndex->readIdentityByDisplayName( connection, _operatorName, instigator ) != ServiceStoreResult::Ok )
                    return;
                if ( _pNameIndex->readIdentityByDisplayName( connection, _targetName, target ) != ServiceStoreResult::Ok )
                    return;
                ServiceChannelOperatorRecord record;
                uint64                       version = 0;
                if ( ServiceSanctionStore::readOperator( connection, instigator._accountID, record, version ) != ServiceStoreResult::Ok )
                    return;
                record._listChannel = { _channelNumber };
                ServiceTransaction transaction;
                ServiceSanctionStore::stageOperator( transaction, instigator._accountID, record, version );
                _targetID  = target._accountID;
                _bAssigned = ServiceCommitRunner::commitOnce( connection, transaction ) == ServiceStoreResult::Ok ? SW_TRUE : SW_FALSE;
            }

        private:
            string                   _operatorName;
            string                   _targetName;
            const IAccountNameIndex* _pNameIndex;
            AccountID                _targetID;
            uint32                   _channelNumber;
            uint8                    _bAssigned : 1;
        };

        /** @brief 개발 명령 `hub.online.suspend` · `hub.online.channeloperator` 입니다. */
        struct OnlineSanctionDevCommandsInternal
        {
            static DevCommandResult runSuspend( const vector<string>& listArgument )
            {
                const optional<OnlineSanctionKits> kits = OnlineSanctionKits::resolve( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
                if ( kits.has_value() == false )
                    return DevCommandFailure::make( "hub.online.suspend: needs a dedicated server with the account kit" );
                kits->get<ServiceStore>().submit( make_unique<OnlineSuspendJob>( kits->get<IAccountNameIndex>(), listArgument[0] ) );
                return DevCommandReply::ok( "hub.online.suspend: queued" );
            }

            static DevCommandResult runChannelOperator( const vector<string>& listArgument )
            {
                const optional<OnlineSanctionKits> kits = OnlineSanctionKits::resolve( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
                if ( kits.has_value() == false )
                    return DevCommandFailure::make( "hub.online.channeloperator: needs a dedicated server with the account kit" );
                int32 number = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, kMaxChannelNumber, number ) == false )
                    return DevCommandFailure::invalidArguments();
                kits->get<ServiceStore>().submit(
                    make_unique<OnlineChannelOperatorJob>( kits->get<IAccountNameIndex>(), listArgument[0], listArgument[2], static_cast<uint32>( number ) ) );
                return DevCommandReply::ok( "hub.online.channeloperator: queued" );
            }

            static constexpr int32 kMaxChannelNumber = 100000;
        };
    } // namespace

    SW_DEV_COMMAND( HubOnlineSuspend, "hub.online.suspend", "hub.online.suspend <display name>", "Suspend an account in the dedicated server's store (development)", &OnlineSanctionDevCommandsInternal::runSuspend );
    SW_DEV_COMMAND( HubOnlineChannelOperator, "hub.online.channeloperator", "hub.online.channeloperator <display name> <channel> <target display name>",
                    "Make an account the operator of a channel in the dedicated server's store (development)", &OnlineSanctionDevCommandsInternal::runChannelOperator );
} // namespace sw

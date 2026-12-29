#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"

#include "Core/File/UserDataPath.h"

#include "Engine/System/Config/GameSelection.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    LocalStoreSubsystem::LocalStoreSubsystem()
        : _channel{}
    {
    }

    LocalStoreSubsystem::LocalStoreSubsystem( unique_ptr<ILocalStore> store )
        : _channel{ std::move( store ) }
    {
    }

    LocalStoreSubsystem::~LocalStoreSubsystem() = default;

    SubsystemInitResult LocalStoreSubsystem::initializeSubsystem()
    {
        // 이미 연 프런트(넘겨받은 저장소 — 테스트의 메모리 저장소)는 다시 열지 않는다. 게임 인스턴스가 그것을 넘겨받아 서면 사용자 데이터 폴더를 쓰지 않는다.
        if ( _channel.isOpen() )
            return SubsystemInitResult::Succeeded;
        INetSecurityProvider* const pSecurityProvider = GameInstanceSubsystem::findSubsystem<INetSecurityProvider>();
        if ( pSecurityProvider == nullptr )
        {
            SW_LOG_ERROR_ID( "LocalStoreSubsystem.GameLocalStoreNeedsINetSecurityProviderGame", "LocalStoreSubsystem needs the INetSecurityProvider game service (device key and sealed slots) - saves are unavailable and the game does not start" );
            return SubsystemInitResult::Failed;
        }
        const expected<void> opened = _channel.open( GameSelection::getName(), *LocalStoreLocation::tryUnderUserData( constant::path::kSaveGamesFolder ), pSecurityProvider );
        if ( opened.has_value() == false ) // 자리는 상수라 늘 풀린다
        {
            SW_LOG_ERROR_ID( "LocalStoreSubsystem.GameLocalStoreCouldNotOpen", "LocalStoreSubsystem could not open the local store: %# - the game does not start", opened.error() );
            return SubsystemInitResult::Failed;
        }
        return SubsystemInitResult::Succeeded;
    }
} // namespace sw

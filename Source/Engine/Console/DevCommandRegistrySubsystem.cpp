#include "pch.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/EngineSubsystemRegistration.h"

namespace sw
{
    namespace
    {
        /** @brief 사용법의 자리 이름(`<password>`)이 비밀인지입니다. */
        bool isSecretUsageToken( string_view usageToken )
        {
            return StringUtil::contains( usageToken, "password", TextCase::IgnoreCase ) || StringUtil::contains( usageToken, "secret", TextCase::IgnoreCase );
        }
    } // namespace

    expected<AbsolutePath, DevCommandFailure> DevCommandRegistrySubsystem::readDiskPathArgument( string_view argument )
    {
        const optional<AbsolutePath> absolutePath = AbsolutePath::tryMake( argument );
        if ( absolutePath.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax512> reason;
            reason.appendFormat( "needs an absolute path (use {out}/...): '%#'", argument );
            return DevCommandFailure::make( reason.view() );
        }
        return *absolutePath;
    }

    bool DevCommandRegistrySubsystem::readCountArgument( string_view argument, uint32& outValue )
    {
        constexpr uint64 kMaxCountArgument = 1000000;
        uint64           value             = 0;
        if ( StringUtil::parseDecimalDigits( argument, value, kMaxCountArgument ) == false )
            return false;
        outValue = static_cast<uint32>( value );
        return true;
    }

    DevCommandRegistrySubsystem::DevCommandRegistrySubsystem()
        : _registration{ "DevCommandRegistrySubsystem", RegistrationOrder::Insertion, true, TextCase::IgnoreCase }
    {
    }

    DevCommandResult DevCommandRegistrySubsystem::run( const DevCommandRegistration& command, const vector<string>& listArgument )
    {
        if ( command._pBoundFunc != nullptr )
            return command._pBoundFunc( command, listArgument );
        return command._pSceneFunc != nullptr ? command._pSceneFunc( SceneIterationKey{}, listArgument ) : command._pFunc( listArgument );
    }

    string DevCommandRegistrySubsystem::makeMaskedLine( const DevCommandRegistration& command, string_view line )
    {
        // 사용법과 줄을 같은 규칙으로 나눈다 — 0 번은 명령 이름, i 번은 i 번째 인자다.
        const vector<string> listUsage   = StringUtil::splitQuotedTokens( StringUtil::isNullOrEmpty( command._pUsage ) ? string_view{} : string_view{ command._pUsage } );
        size_t               firstSecret = 1;
        while ( firstSecret < listUsage.size() && isSecretUsageToken( listUsage[firstSecret] ) == false )
        {
            ++firstSecret;
        }
        const vector<string> listToken = StringUtil::splitQuotedTokens( line );
        if ( firstSecret >= listUsage.size() || firstSecret >= listToken.size() )
            return string( line );
        const bool                               bShifted = listToken.size() > listUsage.size(); // 낱말이 밀렸다 — 어느 것이 비밀의 조각인지 알 수 없다
        StringBuilder<constant::buffer::kMax256> maskedLine;
        for ( size_t tokenIndex = 0; tokenIndex < listToken.size(); ++tokenIndex )
        {
            const bool bSecret = tokenIndex >= firstSecret && ( bShifted || isSecretUsageToken( listUsage[tokenIndex] ) );
            maskedLine.appendFormat( "%#%#", tokenIndex == 0 ? "" : " ", bSecret ? string_view{ "***" } : string_view{ listToken[tokenIndex] } );
        }
        return string( maskedLine.view() );
    }

    bool DevCommandRegistrySubsystem::registerEntry( const DevCommandRegistration* pRegistration )
    {
        // 거절은 사유마다 로그를 남긴다. 조용히 지면 등록자가 그 명령 없이 기동한다.
        if ( pRegistration == nullptr || StringUtil::isNullOrEmpty( pRegistration->_pName ) )
        {
            reportRegistrationRejected( pRegistration == nullptr ? RegistrationResult::NullItem : RegistrationResult::EmptyName, "Dev command", string_view{} );
            return false;
        }
        if ( ( pRegistration->_pFunc != nullptr ) + ( pRegistration->_pSceneFunc != nullptr ) + ( pRegistration->_pBoundFunc != nullptr ) != 1 ) // 본문은 꼭 하나
        {
            reportRegistrationRejected( RegistrationResult::NullItem, "Dev command", pRegistration->_pName );
            return false;
        }
        return _registration.addLogged( pRegistration, "Dev command", pRegistration->_pName ) == RegistrationResult::Added;
    }

    void DevCommandRegistrySubsystem::unregisterEntry( const DevCommandRegistration* pRegistration )
    {
        (void)_registration.remove( pRegistration ); // 등록되어 있지 않은 명령을 빼는 것은 할 일이 없다
    }

    const DevCommandRegistration* DevCommandRegistrySubsystem::findCommand( string_view name ) const
    {
        return _registration.findByName( name );
    }

    uint32 DevCommandRegistrySubsystem::getCount() const
    {
        return _registration.withLock( []( const RegistrationList<const DevCommandRegistration>& list )
        { return list.getCount(); } );
    }

    void DevCommandRegistrySubsystem::collectNames( string_view prefix, vector<string>& outListName ) const
    {
        outListName.clear();
        _registration.withLock( [prefix, &outListName]( const RegistrationList<const DevCommandRegistration>& list )
        {
            for ( const DevCommandRegistration* pRegistration : list.getItems() )
            {
                if ( StringUtil::startsWith( pRegistration->_pName, prefix, TextCase::IgnoreCase ) )
                    outListName.push_back( pRegistration->_pName );
            }
        } );
        VectorUtil::sort( outListName );
    }

    SW_ENGINE_SUBSYSTEM_WITH_SLOT( DevCommandRegistrySubsystem, GameVisible, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( DevCommandRegistrySubsystem ) );
} // namespace sw

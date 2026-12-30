#include "pch.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Dev/Tools/Console/DevConsole.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Data/Content/AssetIndex.h"

#include "Foundation/Reflection/ReflectedValue.h"

#include <limits>

namespace sw
{
    unexpected<DevCommandFailure> DevCommandFailure::make( const Error& error )
    {
        return make( StringUtil::toString( error ) );
    }

    DevCommandResult DevCommandReply::fromReflectedReturn( string_view label, const ReflectedValue& returned )
    {
        if ( const expected<void>* const pDone = returned.findValue<expected<void>>() )
        {
            if ( pDone->has_value() )
                return ok( string( label ) );
            return DevCommandFailure::makeFormat( "%#: %#", label, pDone->error() );
        }
        const bool* const pbReturned = returned.findValue<bool>(); // bool 을 돌려주는 메서드의 false 는 하지 못했다는 답이다
        return okOrFailureFormat( pbReturned == nullptr || *pbReturned, "%# %#", label, returned.toText() );
    }

    namespace
    {
        /** @brief 읽기가 됐고(@p bParsed) @p value 가 범위 안이면 @p outValue 에 담고 true 입니다. 비교를 뒤집어 NaN 도 범위 밖으로 친다. */
        template <typename T>
        [[nodiscard]] bool storeInRange( bool bParsed, const T& value, T minValue, T maxValue, T& outValue )
        {
            const bool bInRange = bParsed && minValue <= value && value <= maxValue;
            if ( bInRange == false )
                return false;
            outValue = value;
            return true;
        }
    } // namespace

    expected<AbsolutePath, DevCommandFailure> DevCommandRegistrySubsystem::readDiskPathArgument( string_view argument )
    {
        const optional<AbsolutePath> absolutePath = AbsolutePath::tryMake( argument );
        if ( absolutePath.has_value() == false )
            return DevCommandFailure::makeFormat( "needs an absolute path (use {out}/...): '%#'", argument );
        return *absolutePath;
    }

    expected<string, DevCommandFailure> DevCommandRegistrySubsystem::readAssetArgument( string_view argument )
    {
        expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( argument );
        if ( target.has_value() == false )
            return DevCommandFailure::make( target.error() );
        return std::move( target->_path );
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

    bool DevCommandRegistrySubsystem::readIntArgument( string_view argument, int32 minValue, int32 maxValue, int32& outValue )
    {
        int32 value{ 0 };
        return storeInRange( StringUtil::parseInt( argument, value ), value, minValue, maxValue, outValue );
    }

    bool DevCommandRegistrySubsystem::readInt64Argument( string_view argument, int64 minValue, int64 maxValue, int64& outValue )
    {
        int64 value{ 0 };
        return storeInRange( StringUtil::parseInt64( argument, value ), value, minValue, maxValue, outValue );
    }

    bool DevCommandRegistrySubsystem::readFloatArgument( string_view argument, float32 minValue, float32 maxValue, float32& outValue )
    {
        float32 value{ 0.0f };
        return storeInRange( StringUtil::parseFloat( argument, value ), value, minValue, maxValue, outValue );
    }

    bool DevCommandRegistrySubsystem::readPositiveFloatArgument( string_view argument, float32& outValue )
    {
        float32 value{ 0.0f };
        // 비교를 뒤집어 NaN 도 범위 밖으로 친다
        if ( StringUtil::parseFloat( argument, value ) == false || ( 0.0f < value ) == false )
            return false;
        outValue = value;
        return true;
    }

    bool DevCommandRegistrySubsystem::readFloat3Argument( const vector<string>& listArgument, size_t first, float3& outValue )
    {
        float3     value;
        const bool bRead = first + 3 <= listArgument.size() && StringUtil::parseFloat( listArgument[first], value._x ) &&
                           StringUtil::parseFloat( listArgument[first + 1], value._y ) && StringUtil::parseFloat( listArgument[first + 2], value._z );
        if ( bRead == false )
            return false;
        outValue = value;
        return true;
    }

    DevCommandRegistrySubsystem::DevCommandRegistrySubsystem()
        : _registration{ RegistrationOrder::Insertion, TextCase::IgnoreCase }
    {
    }

    DevCommandResult DevCommandRegistrySubsystem::run( const DevCommandRegistration& command, const vector<string>& listArgument )
    {
        // 사용법 글이 문법에 맞지 않은 줄은 받는 개수가 없어 여기서 모두 거절된다 — 검사 없이 본문으로 가는 길이 없다.
        if ( command._argumentCounts.hasCount( listArgument.size() ) == false )
            return DevCommandFailure::invalidArguments();
        if ( command._pBoundFunc != nullptr )
            return command._pBoundFunc( command, listArgument );
        if ( command._pConsoleFunc != nullptr )
            return command._pConsoleFunc( DevConsole{}, listArgument );
        return command._pSceneFunc != nullptr ? command._pSceneFunc( DevSceneIterationAccess::getKey(), listArgument ) : command._pFunc( listArgument );
    }

    string DevCommandRegistrySubsystem::makeMaskedLine( const DevCommandRegistration& command, string_view line )
    {
        // 사용법과 줄을 같은 규칙으로 나눈다 — 0 번은 명령 이름, i 번은 i 번째 인자(마스크의 비트 i)다.
        const uint32 secretMask = command._secretArgumentMask & ~1u;
        if ( secretMask == 0 )
            return string( line );
        const size_t   firstSecret = static_cast<size_t>( MathUtil::countTrailingZeros( secretMask ) );
        vector<string> listToken   = StringUtil::splitQuotedTokens( line );
        string         masked; // 원래 줄로 먼저 채운 뒤 덮으면 비밀이 든 옛 블록이 지워지지 않은 채 풀린다
        if ( firstSecret >= listToken.size() )
        {
            masked = string( line ); // 비밀 자리까지 낱말이 없으면 가릴 것이 없다
        }
        else
        {
            const vector<string>                     listUsage = StringUtil::splitQuotedTokens( StringUtil::isNullOrEmpty( command._pUsage ) ? string_view{} : string_view{ command._pUsage } );
            const bool                               bShifted  = listToken.size() > listUsage.size(); // 낱말이 밀렸다 — 어느 것이 비밀의 조각인지 알 수 없다
            StringBuilder<constant::buffer::kMax256> maskedLine;
            for ( size_t tokenIndex = 0; tokenIndex < listToken.size(); ++tokenIndex )
            {
                const bool bMarked = tokenIndex < static_cast<size_t>( std::numeric_limits<uint32>::digits ) && ( ( secretMask >> tokenIndex ) & 1u ) != 0;
                const bool bSecret = tokenIndex >= firstSecret && ( bShifted || bMarked );
                maskedLine.appendFormat( "%#%#", tokenIndex == 0 ? "" : " ", bSecret ? string_view{ "***" } : string_view{ listToken[tokenIndex] } );
            }
            masked = maskedLine.toString();
        }
        StringUtil::wipeSecret( listToken ); // 나눈 낱말 사본에 비밀 인자가 들었다. 가린 줄만 남긴다
        return masked;
    }

    DevCommandResult DevCommandRegistrySubsystem::runTokens( const DevCommandRegistration& command, const vector<string>& listToken, const DevConsole* pConsole )
    {
        vector<string> listArgument( listToken.empty() ? listToken.end() : listToken.begin() + 1, listToken.end() );
        // 개수가 틀린 콘솔 명령은 `run` 이 본문 앞에서 거절한다.
        const bool             bOwnConsole = pConsole != nullptr && command._pConsoleFunc != nullptr && command._argumentCounts.hasCount( listArgument.size() );
        const DevCommandResult result      = bOwnConsole ? command._pConsoleFunc( *pConsole, listArgument ) : run( command, listArgument );
        StringUtil::wipeSecret( listArgument );
        return result;
    }

    Subscription DevCommandRegistrySubsystem::subscribeEntry( const DevCommandRegistration* pRegistration )
    {
        const auto getName = []( const DevCommandRegistration& registration )
        { return registration._pName; };
        const auto hasSingleBody = []( const DevCommandRegistration& registration )
        {
            return ( registration._pFunc != nullptr ) + ( registration._pSceneFunc != nullptr ) + ( registration._pBoundFunc != nullptr ) + ( registration._pConsoleFunc != nullptr ) == 1;
        };
        if ( RegistrationUtil::validate( pRegistration, "Dev command", getName, hasSingleBody ) == false )
            return {};
        if ( pRegistration->_argumentCounts.isValid() == false )
        {
            // 매크로 등록은 컴파일이 멈추므로 여기는 실행 중에 지은 줄(반사 명령 · 테스트)만 온다.
            SW_LOG_ERROR_ID( "DevCommand.UsageGrammar", "개발 명령 '%#' 을 등록하지 않는다 - 사용법 글이 문법에 맞지 않는다(DevCommandArgumentCounts): '%#'", pRegistration->_pName,
                             pRegistration->_pUsage != nullptr ? pRegistration->_pUsage : "" );
            return {};
        }
        return _registration.subscribe( pRegistration, "Dev command", pRegistration->_pName );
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

    SW_ENGINE_SUBSYSTEM( DevCommandRegistrySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw

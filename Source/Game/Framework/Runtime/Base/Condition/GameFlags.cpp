#include "pch.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"

#include <algorithm>
#include <limits>

namespace sw
{
    ConditionNameResolver GameFlags::makeNameResolver()
    {
        return ConditionNameResolver::declared( kConditionName, &FlagRegistry::isDeclared );
    }

    ConditionNameResolver GameFlags::makeSubjectNameResolver()
    {
        return ConditionNameResolver::declared( kConditionName, &FlagRegistry::isDeclared, ConditionFlagAccess::EveryScope );
    }

    GameFlags::GameFlags()
        : GameFlags( FlagScope::World )
    {
    }

    GameFlags::GameFlags( FlagScope scope )
        : _mapFlag{}
        , _revision{ 0 }
        , _scope{ scope }
    {
    }

    bool GameFlags::supportsScope( FlagScope scope ) const
    {
        return scope == _scope || ( _scope == FlagScope::Player && scope == FlagScope::Party );
    }

    void GameFlags::setFlag( const FlagName& flag, int32 value )
    {
        if ( flag.isValid() == false )
            return;
        const auto mapIter = _mapFlag.find( flag );
        if ( mapIter == _mapFlag.end() && rejectForeignFlag( flag ) ) // 이미 든 플래그는 들어올 때 보았다
            return;
        if ( value == 0 )
        {
            if ( mapIter == _mapFlag.end() )
                return;
            _mapFlag.erase( mapIter );
            ++_revision;
            return;
        }
        if ( mapIter != _mapFlag.end() )
        {
            if ( mapIter->second == value )
                return;
            mapIter->second = value;
        }
        else
        {
            _mapFlag[flag] = value;
        }
        ++_revision;
    }

    int32 GameFlags::addFlag( const FlagName& flag, int32 delta )
    {
        if ( rejectForeignFlag( flag ) )
            return 0;
        // int32 넘침은 정의되지 않은 동작이라 범위에서 멈춘다(데이터가 정한 값 · 저장본의 값이 더해진다).
        const int64 sum   = static_cast<int64>( getFlag( flag ) ) + delta;
        const int32 value = static_cast<int32>( MathUtil::clamp( sum, static_cast<int64>( std::numeric_limits<int32>::min() ), static_cast<int64>( std::numeric_limits<int32>::max() ) ) );
        setFlag( flag, value );
        return getFlag( flag );
    }

    int32 GameFlags::getFlag( const FlagName& flag ) const
    {
        const auto mapIter = _mapFlag.find( flag );
        if ( mapIter != _mapFlag.end() )
            return mapIter->second;
        (void)rejectForeignFlag( flag ); // 남의 범위를 물은 0 을 "꺼짐" 으로 읽지 않게 오류로 알린다
        return 0;
    }

    optional<int32> GameFlags::findDeclaredFlag( string_view name ) const
    {
        const optional<FlagName>  flag  = FlagRegistry::find( name );
        const optional<FlagScope> scope = flag.has_value() ? FlagRegistry::findScope( *flag ) : nullopt;
        if ( scope.has_value() == false || supportsScope( *scope ) == false )
            return nullopt;
        return getFlag( *flag );
    }

    bool GameFlags::hasFlag( const FlagName& flag ) const
    {
        return getFlag( flag ) != 0; // 값 0 은 표에 담지 않으므로 든 플래그는 늘 0 이 아니다
    }

    bool GameFlags::clearFlag( const FlagName& flag )
    {
        const bool bHad = hasFlag( flag );
        setFlag( flag, 0 );
        return bHad;
    }

    void GameFlags::endRun( const OwnerKey<WorldSubsystem>& /*key*/ )
    {
        (void)clearLifetime( FlagLifetime::Run ); // 지운 수는 테스트만 본다
    }

    int32 GameFlags::clearLifetime( FlagLifetime lifetime )
    {
        vector<FlagName> listEnded;
        for ( const auto& [flag, value] : _mapFlag )
        {
            const optional<FlagLifetime> declared = FlagRegistry::findLifetime( flag );
            if ( declared.has_value() && *declared >= lifetime )
                listEnded.push_back( flag );
        }
        for ( const FlagName& flag : listEnded )
        {
            _mapFlag.erase( flag );
        }
        if ( listEnded.empty() == false )
            ++_revision;
        return static_cast<int32>( listEnded.size() );
    }

    void GameFlags::clear()
    {
        if ( _mapFlag.empty() )
            return;
        _mapFlag.clear();
        ++_revision;
    }

    bool GameFlags::evaluate( const ConditionExpr& expression ) const
    {
        return expression.evaluate( makeContext() );
    }

    GameplayContext GameFlags::makeContext() const
    {
        GameplayContext context;
        context.set<GameFlagsContextKey>( this );
        return context;
    }

    void GameFlags::fillEntries( vector<GameFlagEntry>& outListEntry ) const
    {
        outListEntry.clear();
        outListEntry.reserve( _mapFlag.size() );
        for ( const auto& [flag, value] : _mapFlag )
        {
            outListEntry.push_back( GameFlagEntry{ flag, value } );
        }
        VectorUtil::sort( outListEntry, []( const GameFlagEntry& lhs, const GameFlagEntry& rhs )
        {
            return StringUtil::compare( lhs._name.getString(), rhs._name.getString(), TextCase::IgnoreCase ) < 0;
        } );
    }

    bool GameFlags::rejectForeignFlag( const FlagName& flag ) const
    {
        const optional<FlagScope> scope = FlagRegistry::findScope( flag );
        if ( scope.has_value() == false || supportsScope( *scope ) )
            return false;
        SW_LOG_ERROR_ID( "GameFlags.ScopeMismatch", "플래그 '%#' 의 범위(FlagScope %#)는 이 표(FlagScope %#)의 것이 아니다 - 읽지도 쓰지도 않는다. 선언의 scope 나 쓰는 자리를 고친다", flag.getString(),
                         static_cast<uint32>( *scope ), static_cast<uint32>( _scope ) );
        return true;
    }

    void GameFlags::restoreEntries( const vector<GameFlagEntry>& listEntry )
    {
        _mapFlag.clear();
        for ( const GameFlagEntry& entry : listEntry )
        {
            if ( entry._name.isValid() && entry._value != 0 )
                _mapFlag[entry._name] = entry._value;
        }
        ++_revision;
    }

    void GameFlags::serializeState( StateIO& io )
    {
        vector<GameFlagEntry> listEntry;
        fillEntries( listEntry );
        // 칸마다 이름 길이(4) + 값(4) 이상. 이름은 표 철자로 싣는다.
        // 표에 없는 이름은 그 플래그만 경고하고 버린다 — 플래그는 서로 묶이지 않은 칸이라, 꺼진 모드가 선언한 플래그 하나 때문에 판 전체를 거절하면
        // 모드를 끈 판 복구(`ModSetDigest.SaveModMissing` 은 "그 내용만 빠지고 이어 간다" 를 약속한다)가 막힌다. 베데스다 · 언리얼 세이브도 없는 콘텐츠의 칸만 버린다.
        io.list( listEntry, 8, [&]( GameFlagEntry& entry )
        {
            hashed_string name = entry._name.getName();
            io.value( name );
            io.value( entry._value );
            if ( io.isReading() == false || io.isOk() == false )
                return;
            const optional<FlagName> found = FlagRegistry::find( name.view() );
            if ( name.empty() == false && found.has_value() == false )
                SW_LOG_WARNING_ID( "GameFlags.SavedFlagUndeclared", "the save sets flag '%#', which no flags table declares (its mod is off or the flag was removed) - the flag is dropped", name.c_str() );
            const optional<FlagScope> scope  = found.has_value() ? FlagRegistry::findScope( *found ) : nullopt;
            const bool                bMoved = scope.has_value() && supportsScope( *scope ) == false;
            if ( bMoved )
                SW_LOG_WARNING_ID( "GameFlags.SavedFlagScopeMoved", "세이브의 플래그 '%#' 는 선언의 범위가 바뀌어 이 표의 것이 아니다 - 버린다", name.c_str() );
            entry._name = scope.has_value() && bMoved == false ? *found : FlagName{}; // 빈 이름 칸은 `restoreEntries` 가 넣지 않는다
        } );
        if ( io.isReading() && io.isOk() )
            restoreEntries( listEntry );
    }

} // namespace sw

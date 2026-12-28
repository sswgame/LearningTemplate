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

    GameFlags::GameFlags()
        : _flagMap{}
        , _revision{ 0 }
    {
    }

    void GameFlags::setFlag( const FlagName& flag, int32 value )
    {
        if ( flag.isValid() == false )
            return;
        const auto mapIter = _flagMap.find( flag );
        if ( value == 0 )
        {
            if ( mapIter == _flagMap.end() )
                return;
            _flagMap.erase( mapIter );
            ++_revision;
            return;
        }
        if ( mapIter != _flagMap.end() )
        {
            if ( mapIter->second == value )
                return;
            mapIter->second = value;
        }
        else
        {
            _flagMap[flag] = value;
        }
        ++_revision;
    }

    int32 GameFlags::addFlag( const FlagName& flag, int32 delta )
    {
        // int32 넘침은 정의되지 않은 동작이라 범위에서 멈춘다(데이터가 정한 값 · 저장본의 값이 더해진다).
        const int64 sum   = static_cast<int64>( getFlag( flag ) ) + delta;
        const int32 value = static_cast<int32>( MathUtil::clamp( sum, static_cast<int64>( std::numeric_limits<int32>::min() ), static_cast<int64>( std::numeric_limits<int32>::max() ) ) );
        setFlag( flag, value );
        return value;
    }

    int32 GameFlags::getFlag( const FlagName& flag ) const
    {
        const auto mapIter = _flagMap.find( flag );
        return mapIter != _flagMap.end() ? mapIter->second : 0;
    }

    optional<int32> GameFlags::findDeclaredFlag( string_view name ) const
    {
        const optional<FlagName> flag = FlagRegistry::find( name );
        if ( flag.has_value() == false )
            return nullopt;
        return getFlag( *flag );
    }

    bool GameFlags::hasFlag( const FlagName& flag ) const
    {
        return ContainerUtil::contains( _flagMap, flag );
    }

    bool GameFlags::clearFlag( const FlagName& flag )
    {
        const bool bHad = hasFlag( flag );
        setFlag( flag, 0 );
        return bHad;
    }

    int32 GameFlags::clearLifetime( FlagLifetime lifetime )
    {
        vector<FlagName> endedList;
        for ( const auto& [flag, value] : _flagMap )
        {
            const optional<FlagLifetime> declared = FlagRegistry::findLifetime( flag );
            if ( declared.has_value() && *declared >= lifetime )
                endedList.push_back( flag );
        }
        for ( const FlagName& flag : endedList )
        {
            _flagMap.erase( flag );
        }
        if ( endedList.empty() == false )
            ++_revision;
        return static_cast<int32>( endedList.size() );
    }

    void GameFlags::clear()
    {
        if ( _flagMap.empty() )
            return;
        _flagMap.clear();
        ++_revision;
    }

    bool GameFlags::evaluate( const ConditionExpr& expression ) const
    {
        GameplayContext context;
        context.set<GameFlagsContextKey>( this );
        return expression.evaluate( context );
    }

    void GameFlags::fillEntries( vector<GameFlagEntry>& outEntries ) const
    {
        outEntries.clear();
        outEntries.reserve( _flagMap.size() );
        for ( const auto& [flag, value] : _flagMap )
        {
            outEntries.push_back( GameFlagEntry{ flag, value } );
        }
        VectorUtil::sort( outEntries, []( const GameFlagEntry& lhs, const GameFlagEntry& rhs )
        {
            return StringUtil::compare( lhs._name.getString(), rhs._name.getString(), TextCase::IgnoreCase ) < 0;
        } );
    }

    void GameFlags::restoreEntries( const vector<GameFlagEntry>& entries )
    {
        _flagMap.clear();
        for ( const GameFlagEntry& entry : entries )
        {
            if ( entry._name.isValid() && entry._value != 0 )
                _flagMap[entry._name] = entry._value;
        }
        ++_revision;
    }

    void GameFlags::serializeState( StateIO& io )
    {
        vector<GameFlagEntry> entries;
        fillEntries( entries );
        // 칸마다 이름 길이(4) + 값(4) 이상. 이름은 표 철자로 싣는다.
        // 표에 없는 이름은 그 플래그만 경고하고 버린다 — 플래그는 서로 묶이지 않은 칸이라, 꺼진 모드가 선언한 플래그 하나 때문에 판 전체를 거절하면
        // 모드를 끈 판 복구(`ModSetDigest.SaveModMissing` 은 "그 내용만 빠지고 이어 간다" 를 약속한다)가 막힌다. 베데스다 · 언리얼 세이브도 없는 콘텐츠의 칸만 버린다.
        io.list( entries, 8, [&]( GameFlagEntry& entry )
        {
            hashed_string name = entry._name.getName();
            io.value( name );
            io.value( entry._value );
            if ( io.isReading() == false || io.isOk() == false )
                return;
            const optional<FlagName> found = FlagRegistry::find( name.view() );
            if ( name.empty() == false && found.has_value() == false )
                SW_LOG_WARNING_ID( "GameFlags.SavedFlagUndeclared", "the save sets flag '%#', which no flags table declares (its mod is off or the flag was removed) - the flag is dropped", name.c_str() );
            entry._name = found.has_value() ? *found : FlagName{}; // 빈 이름 칸은 `restoreEntries` 가 넣지 않는다
        } );
        if ( io.isReading() && io.isOk() )
            restoreEntries( entries );
    }

} // namespace sw

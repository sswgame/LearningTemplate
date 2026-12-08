#include "pch.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Behavior/ConditionExpr.h"
#include "Engine/Behavior/FlagRegistry.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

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
        : _mapFlag{}
        , _revision{ 0 }
    {
    }

    void GameFlags::setFlag( const FlagName& flag, int32 value )
    {
        if ( flag.isValid() == false )
            return;
        const auto mapIter = _mapFlag.find( flag );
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
        // int32 넘침은 정의되지 않은 동작이라 범위에서 멈춘다(데이터가 정한 값 · 저장본의 값이 더해진다).
        const int64 sum   = static_cast<int64>( getFlag( flag ) ) + delta;
        const int32 value = static_cast<int32>( MathUtil::clamp( sum, static_cast<int64>( std::numeric_limits<int32>::min() ), static_cast<int64>( std::numeric_limits<int32>::max() ) ) );
        setFlag( flag, value );
        return value;
    }

    int32 GameFlags::getFlag( const FlagName& flag ) const
    {
        const auto mapIter = _mapFlag.find( flag );
        return mapIter != _mapFlag.end() ? mapIter->second : 0;
    }

    bool GameFlags::hasFlag( const FlagName& flag ) const
    {
        return _mapFlag.find( flag ) != _mapFlag.end();
    }

    bool GameFlags::clearFlag( const FlagName& flag )
    {
        const bool bHad = hasFlag( flag );
        setFlag( flag, 0 );
        return bHad;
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
        GameplayContext context;
        context.set<GameFlagsSlot>( this );
        return expression.evaluate( context );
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
        // 칸마다 이름 길이(4) + 값(4) 이상. 이름은 표 철자로 싣고 표에 없는 이름은 읽기를 거절한다(`StateIO::declaredName`).
        io.list( listEntry, 8, [&]( GameFlagEntry& entry )
        {
            io.value( entry._name );
            io.value( entry._value );
        } );
        if ( io.isReading() && io.isOk() )
            restoreEntries( listEntry );
    }

} // namespace sw

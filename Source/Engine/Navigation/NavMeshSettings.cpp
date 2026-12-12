#include "pch.h"

#include "Engine/Navigation/NavMeshSettings.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Config/EngineDefaultSettings.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Navigation/NavPath.h"
#include "Engine/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    const NavMeshSettings& NavMeshSettings::getDefault()
    {
        return EngineDefaultSettings<NavMeshSettings, &EngineDefaultAssets::_navMeshSettings>::get();
    }

    void NavMeshSettings::validate( ValidationContext& context ) const
    {
        // 영역과 에이전트 종류는 데이터가 선언한다. 비었다고 코드가 "Default" 를 지어 채우지 않는다.
        if ( _listArea.empty() || _listAgentType.empty() )
            context.addError( "NavMeshSettings.NavigationSettingsNeedLeast", "Navigation settings need at least one area and one agent type (%# areas, %# agent types declared)", _listArea.size(), _listAgentType.size() );
        if ( _listArea.size() > NavigationConstant::kMaxAreaCount )
            context.addError( "NavMeshSettings.NavigationSettingsDeclareAreas", "Navigation settings declare %# areas - at most %# are supported", _listArea.size(), NavigationConstant::kMaxAreaCount );
        const TypeInfo* const pType = StaticType();
        if ( pType == nullptr )
        {
            context.addError( "NavMeshSettings.RangesUnchecked", "Navigation settings type is not registered, so the declared ranges cannot be checked" );
        }
        else
        {
            vector<string> listRangeError;
            PropertyConstraints::collectRangeErrors( *pType, ObjectAddress{ this }, string(), listRangeError );
            for ( const string& rangeError : listRangeError )
            {
                context.addError( "NavMeshSettings.ValueOutOfRange", "Navigation settings: %#", rangeError.c_str() );
            }
        }
        for ( size_t areaIndex = 0; areaIndex < _listArea.size(); ++areaIndex )
        {
            const NavAreaDef& area = _listArea[areaIndex];
            if ( area._name.empty() )
                context.addError( "NavMeshSettings.NavigationAreaNeedsName", "Navigation area %# needs a name", areaIndex );
            for ( size_t otherIndex = areaIndex + 1; otherIndex < _listArea.size(); ++otherIndex )
            {
                if ( _listArea[otherIndex]._name == area._name )
                    context.addError( "NavMeshSettings.NavigationAreaDeclaredTwice", "Navigation area '%#' is declared twice", area._name.c_str() );
            }
        }
        for ( size_t typeIndex = 0; typeIndex < _listAgentType.size(); ++typeIndex )
        {
            const NavAgentTypeDef& agentType = _listAgentType[typeIndex];
            if ( agentType._name.empty() )
                context.addError( "NavMeshSettings.NavigationAgentTypeNo", "Navigation agent type %# has no name", typeIndex );
            for ( size_t otherIndex = typeIndex + 1; otherIndex < _listAgentType.size(); ++otherIndex )
            {
                if ( _listAgentType[otherIndex]._name == agentType._name )
                    context.addError( "NavMeshSettings.NavigationAgentTypeDeclared", "Navigation agent type '%#' is declared twice", agentType._name.c_str() );
            }
        }
        if ( _defaultAgentType.empty() == false && findAgentType( _defaultAgentType ) == nullptr )
            context.addError( "NavMeshSettings.NavigationDefaultAgentType", "Navigation default agent type '%#' is not declared", _defaultAgentType.c_str() );
    }

    const NavAgentTypeDef* NavMeshSettings::findAgentType( const hashed_string& name ) const
    {
        const hashed_string& wanted = name.empty() ? _defaultAgentType : name;
        if ( wanted.empty() )
            return _listAgentType.empty() ? nullptr : &_listAgentType.front();
        return VectorUtil::findBy<&NavAgentTypeDef::_name>( _listAgentType, wanted );
    }

    optional<uint8> NavMeshSettings::findAreaIndex( const hashed_string& name ) const
    {
        const size_t count = _listArea.size() < NavigationConstant::kMaxAreaCount ? _listArea.size() : NavigationConstant::kMaxAreaCount;
        for ( size_t areaIndex = 0; areaIndex < count; ++areaIndex )
        {
            if ( _listArea[areaIndex]._name == name )
                return static_cast<uint8>( areaIndex );
        }
        return nullopt;
    }

    NavQueryFilter NavMeshSettings::makeDefaultFilter() const
    {
        NavQueryFilter filter;
        const size_t   count = _listArea.size() < NavigationConstant::kMaxAreaCount ? _listArea.size() : NavigationConstant::kMaxAreaCount;
        for ( size_t areaIndex = 0; areaIndex < count; ++areaIndex )
        {
            filter._arrAreaCost[areaIndex] = _listArea[areaIndex]._cost;
        }
        return filter;
    }

    uint64 NavMeshSettings::computeAgentTypeHash( const NavAgentTypeDef& agentType )
    {
        Hasher hasher( Hash::compute( agentType._name.c_str(), agentType._name.size(), TextCase::IgnoreCase ) );
        hasher.add<float32>( agentType._radius );
        hasher.add<float32>( agentType._height );
        hasher.add<float32>( agentType._maxClimb );
        hasher.add<float32>( agentType._maxSlope.radians() );
        hasher.add<float32>( agentType._cellSize );
        hasher.add<float32>( agentType._cellHeight );
        hasher.add<uint32>( agentType._tileSize );
        hasher.add<uint32>( agentType._minRegionSize );
        hasher.add<uint32>( agentType._mergeRegionSize );
        hasher.add<float32>( agentType._maxEdgeLength );
        hasher.add<float32>( agentType._maxEdgeError );
        hasher.add<float32>( agentType._detailSampleDistance );
        hasher.add<float32>( agentType._detailSampleMaxError );
        // 장애물 방식이 바뀌면 쿠킹본의 바이트 종류(타일 · 높이 층)가 바뀐다 — 낡은 쿠킹본으로 읽지 않는다. 기본(다시 베이크)은 섞지 않아 있던 쿠킹본이 그대로 맞는다.
        if ( agentType._obstacleMode != NavObstacleMode::RebakeTiles )
            hasher.add<uint32>( static_cast<uint32>( agentType._obstacleMode ) );
        return hasher.finish();
    }

    /** @brief 내비메시 설정 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( NavMeshSettings, AssetTypeDef::makeDataFile( "navmeshsettings", AssetPathRule{ {}, {}, "navmeshsettings.xml" }, AssetTypeLoader::of<NavMeshSettings>() ) );
} // namespace sw

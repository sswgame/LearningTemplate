#include "pch.h"

#include "Game/Framework/Runtime/Base/Flow/WorldDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/World/Scene/SceneDocument.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    const WorldEntranceDef* WorldDef::findEntrance( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&WorldEntranceDef::_id>( _listEntrance, name );
    }

    string WorldDef::makeSubLevelName() const
    {
        string name{ "world:" };
        name.append( _id.view() );
        return name;
    }

    hashed_string WorldDef::makeObjectName( const hashed_string& object ) const
    {
        if ( _entry != SceneEntryMode::SubLevel )
            return object;
        string name = makeSubLevelName();
        name.append( "/" );
        name.append( object.view() );
        return hashed_string( name );
    }

    bool WorldDef::validateProperties( ValidationContext& context ) const
    {
        const utf8* const pID    = _id.c_str();
        bool              bValid = true;
        if ( ( _entry == SceneEntryMode::DataLayer ) == _layer.empty() )
        {
            context.addError( "WorldCatalog.LayerField", "world '%#': 'layer' names the data layer to switch on - entry=\"DataLayer\" needs it and no other entry takes it", pID );
            bValid = false;
        }
        const bool bPlaced = _position != float3{} || _rotation != float3{};
        if ( bPlaced && _entry != SceneEntryMode::SubLevel )
        {
            context.addError( "WorldCatalog.PlacementField", "world '%#': only entry=\"SubLevel\" takes 'position' and 'rotation'", pID );
            bValid = false;
        }
        // 레이어의 상태는 바탕 씬이 떠 두고 버린다(`SceneDataLayerSubsystem`) — 레이어 하나만 따로 되돌리는 길이 없으므로 적어 둔 수명이 듣지 않는 줄을 받지 않는다.
        const bool bOwnLifetime = _lifetime != WorldLifetime::Save || _reset != WorldReset::Never;
        if ( _entry == SceneEntryMode::DataLayer && bOwnLifetime )
        {
            context.addError( "WorldCatalog.LayerLifetime", "world '%#': a data layer lives as long as the scene it belongs to - write 'lifetime' and 'reset' on the world of that scene", pID );
            bValid = false;
        }
        // 진행을 데려가지 않는 월드의 시계는 바깥 시계와 다르다 — 떠난 날짜(안의 시계)와 돌아올 때의 날짜(바깥 시계)를 견줄 수 없다.
        if ( _reset == WorldReset::GameDay && _bCarryProgress == false )
        {
            context.addError( "WorldCatalog.ResetClock", "world '%#': reset=\"GameDay\" compares the day it was left with the day outside - carryProgress=\"false\" gives it a clock of its own", pID );
            bValid = false;
        }
        const bool bCarriesAll = _bCarryProgress && _bCarryPlayer;
        if ( _entry == SceneEntryMode::SubLevel && bCarriesAll == false )
        {
            context.addError( "WorldCatalog.CarryField", "world '%#': a sub-level stands in the scene the player is already in, so nothing is carried - only entries that open a scene take 'carryProgress' and 'carryPlayer'", pID );
            bValid = false;
        }
        if ( const WorldEntranceDef* const pRepeated = VectorUtil::findDuplicateBy<&WorldEntranceDef::_id>( _listEntrance ) )
        {
            context.addError( "WorldCatalog.RepeatedEntrance", "world '%#' has two entrances named '%#'", pID, pRepeated->_id.c_str() );
            bValid = false;
        }
        return bValid;
    }

    bool WorldDef::validateScene( const SceneDocument& document ) const
    {
        const utf8* const pID    = _id.c_str();
        bool              bValid = true;
        const bool        bCells = document._sceneSettings._bStreaming || document._listStreamingCell.empty() == false;
        if ( _entry == SceneEntryMode::SubLevel && document.usesDataLayers() )
        {
            SW_LOG_ERROR_ID( "WorldDef.SubLevelWithLayers", "월드 '%#': 데이터 레이어를 쓰는 씬 '%#' 은 하위 레벨로 열 수 없습니다 - entry=\"SceneSwitch\" 로 여십시오", pID, _map.c_str() );
            bValid = false;
        }
        const bool bRotated = _rotation != float3{};
        if ( bRotated && bCells )
        {
            SW_LOG_ERROR_ID( "WorldDef.RotatedCells", "월드 '%#': 셀을 나눈 씬 '%#' 은 회전해 얹을 수 없습니다(격자가 축에 나란합니다)", pID, _map.c_str() );
            bValid = false;
        }
        if ( _entry == SceneEntryMode::Streaming && bCells == false )
        {
            SW_LOG_ERROR_ID( "WorldDef.SceneNotStreaming", "월드 '%#': 씬 '%#' 은 스트리밍하지 않습니다 - entry=\"SceneSwitch\" 로 여십시오", pID, _map.c_str() );
            bValid = false;
        }
        if ( _entry == SceneEntryMode::DataLayer && document._sceneSettings.findDataLayer( _layer ) == nullptr )
        {
            SW_LOG_ERROR_ID( "WorldDef.LayerMissing", "월드 '%#': 씬 '%#' 에 데이터 레이어 '%#' 이 없습니다", pID, _map.c_str(), _layer );
            bValid = false;
        }
        for ( const WorldEntranceDef& entrance : _listEntrance )
        {
            string role{ "입구 " };
            role.append( entrance._id.view() );
            bValid = validateSceneObject( document, entrance._object, role ) && bValid;
        }
        return bValid;
    }

    bool WorldDef::validateSceneObject( const SceneDocument& document, const hashed_string& object, string_view role ) const
    {
        const string_view name = object.view();
        if ( VectorUtil::containsBy<&SceneDocument::GameObjectNode::_name>( document._listGameObjectNode, name ) )
            return true;
        const SceneDocument::StreamingCell* const pCell = VectorUtil::findIf( document._listStreamingCell, [name]( const SceneDocument::StreamingCell& cell )
        { return VectorUtil::containsBy<&SceneDocument::GameObjectNode::_name>( cell._listGameObjectNode, name ); } );
        if ( pCell != nullptr )
            SW_LOG_ERROR_ID( "WorldDef.ObjectInStreamingCell", "월드 '%#': '%#' 의 오브젝트 '%#' 이 씬 '%#' 의 스트리밍 셀에 들어 쓸 때 올라 있지 않을 수 있습니다 - 오브젝트에 _bAlwaysLoaded=\"true\" 를 적으십시오", _id.c_str(), role, name, _map.c_str() );
        else
            SW_LOG_ERROR_ID( "WorldDef.ObjectMissing", "월드 '%#': '%#' 의 오브젝트 '%#' 이 씬 '%#' 에 없습니다", _id.c_str(), role, name, _map.c_str() );
        return false;
    }
} // namespace sw

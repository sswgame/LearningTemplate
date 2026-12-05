#include "pch.h"

#include "Engine/Scene/SceneSettings.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    const SceneDataLayerDef* SceneSettings::findDataLayer( string_view name ) const
    {
        for ( const SceneDataLayerDef& layer : _listDataLayer )
        {
            if ( layer._name == name )
                return &layer;
        }
        return nullptr;
    }

    const string* SceneSettings::findUndeclaredDataLayer( const vector<string>& listLayer ) const
    {
        for ( const string& layer : listLayer )
        {
            if ( findDataLayer( layer ) == nullptr )
                return &layer;
        }
        return nullptr;
    }

    void SceneSettings::validate( ValidationContext& context ) const
    {
        for ( size_t layerIndex = 0; layerIndex < _listDataLayer.size(); ++layerIndex )
        {
            const string& name = _listDataLayer[layerIndex]._name;
            // 쉼표는 씬 오브젝트의 `layers` 칸을 가른다 — 이름에 들면 읽을 때 다른 레이어가 된다.
            const bool bBadName = name.empty() || name.find( ',' ) != string::npos;
            if ( bBadName || findDataLayer( name ) != &_listDataLayer[layerIndex] )
                context.addError( "SceneSettings.DataLayerNameInvalid", "Scene declares data layer '%#' with an empty, comma-separated or repeated name", name );
        }
        if ( _packing.empty() == false && ( usesStaticMeshPacking() == false || _bStreaming ) )
            context.addError( "SceneSettings.PackingInvalid", "Scene packs '%#' - packing takes '%#' only and a streaming scene does not pack", _packing, kPackStaticMeshes );
        if ( ( _originRebaseDistance >= 0.0f ) == false || MathUtil::isFinite( _originRebaseDistance ) == false )
            context.addError( "SceneSettings.OriginRebaseDistanceInvalid", "Scene has an origin rebase distance that is negative or not finite (%#)", _originRebaseDistance );
        if ( _bStreaming == false )
            return;
        StreamingCellGrid grid;
        if ( StreamingCellGrid::tryCreate( _cellGrid, grid ) == false )
            context.addError( "SceneSettings.SceneStreamsButCell", "Scene streams but its cell grid is not usable (cell size %#, loading radius %#)", _cellGrid._cellSize, _cellGrid._loadingRadius );
        if ( _maxCellLoadsPerFrame == 0 )
            context.addError( "SceneSettings.SceneStreamsButLoads", "Scene streams but loads no cell per frame (_maxCellLoadsPerFrame is 0)" );
        if ( _addToWorldBudgetMicroseconds == 0 )
            context.addError( "SceneSettings.SceneStreamsNoBuildBudget", "Scene streams but has no time to add cells to the world (_addToWorldBudgetMicroseconds is 0)" );
        // 무한 여유는 셀을 영영 내리지 않는다.
        if ( ( _unloadMargin >= 0.0f ) == false || MathUtil::isFinite( _unloadMargin ) == false )
            context.addError( "SceneSettings.SceneNegativeUnloadMargin", "Scene has an unload margin that is negative or not finite (%#)", _unloadMargin );
    }
} // namespace sw

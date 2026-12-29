#include "pch.h"

#include "Engine/World/Scene/SceneSettings.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct SceneSettingsInternal
        {
            /** @brief ASCII 제어 문자의 끝(이 값 미만이 제어 문자)과 DEL 입니다. 레이어 이름에 들지 않는다. */
            static constexpr uint8 kFirstPrintable = 0x20u;
            static constexpr uint8 kDelete         = 0x7Fu;
        };
    } // namespace

    const SceneDataLayerDef* SceneSettings::findDataLayer( string_view name ) const
    {
        return VectorUtil::findBy<&SceneDataLayerDef::_name>( _listDataLayer, name );
    }

    const string* SceneSettings::findUndeclaredDataLayer( const vector<string>& listLayer ) const
    {
        return VectorUtil::findIf( listLayer, [this]( const string& layer )
        { return findDataLayer( layer ) == nullptr; } );
    }

    void SceneSettings::validate( ValidationContext& context ) const
    {
        unordered_set<string_view> uniqueName; // 이름마다 목록을 찾으면 레이어 수의 제곱이다
        for ( const SceneDataLayerDef& layer : _listDataLayer )
        {
            const string& name = layer._name;
            // 쉼표는 씬 오브젝트의 `layers` 칸을 가르고, 앞뒤 공백 · 제어 문자는 그 칸을 다시 읽거나 손으로 고칠 때 같은 글로 남지 않는다. 이름에 들면 다른 레이어가 된다.
            bool bBadName = name.empty() || name.front() == ' ' || name.back() == ' ';
            for ( const char character : name )
            {
                const uint8 code = static_cast<uint8>( character );
                bBadName         = bBadName || character == ',' || code < SceneSettingsInternal::kFirstPrintable || code == SceneSettingsInternal::kDelete;
            }
            const bool bRepeated = uniqueName.insert( string_view{ name } ).second == false;
            if ( bBadName || bRepeated )
                context.addError( "SceneSettings.DataLayerNameInvalid", "Scene declares data layer '%#' with an empty or repeated name, a comma, a control character or spaces at the ends", name );
        }
        const bool bPackingRefused = usesStaticMeshPacking() == false || _bStreaming;
        if ( _packing.empty() == false && bPackingRefused )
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

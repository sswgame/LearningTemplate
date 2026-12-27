#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportOverlayLayout.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/System/Config/ConfigSubsystem.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct EditorViewportOverlayLayoutInternal
        {
            /** @brief 바가 놓일 수 있는 남는 공간(뷰포트 − 바, 음수면 0)입니다. */
            static float2 computeFreeSpace( const float2& barSize, const float2& viewSize )
            {
                return float2{ MathUtil::max( viewSize._x - barSize._x, 0.0f ), MathUtil::max( viewSize._y - barSize._y, 0.0f ) };
            }

            static float32 toFraction( float32 position, float32 freeSpace ) { return freeSpace > 0.0f ? MathUtil::saturate( position / freeSpace ) : 0.0f; }
        };
    } // namespace

    void EditorViewportOverlayLayout::registerBar( const EditorOverlayBarState& defaultState )
    {
        EditorOverlayBarState* pKnown = VectorUtil::findBy<&EditorOverlayBarState::_id>( _defaultList, defaultState._id );
        if ( pKnown != nullptr )
            *pKnown = defaultState;
        else
            _defaultList.push_back( defaultState );
        if ( findBar( defaultState._id ) == nullptr )
            _bars.push_back( defaultState );
    }

    EditorOverlayBarState* EditorViewportOverlayLayout::findBar( string_view barID )
    {
        return VectorUtil::findBy<&EditorOverlayBarState::_id>( _bars, barID );
    }

    const EditorOverlayBarState* EditorViewportOverlayLayout::findBar( string_view barID ) const
    {
        return VectorUtil::findBy<&EditorOverlayBarState::_id>( _bars, barID );
    }

    void EditorViewportOverlayLayout::resetToDefault()
    {
        _bars = _defaultList;
    }

    float2 EditorViewportOverlayLayout::computePosition( const EditorOverlayBarState& state, const float2& barSize, const float2& viewSize )
    {
        const float2 freeSpace = EditorViewportOverlayLayoutInternal::computeFreeSpace( barSize, viewSize );
        float2       fraction  = float2{ MathUtil::saturate( state._fraction._x ), MathUtil::saturate( state._fraction._y ) };
        switch ( state._dock )
        {
            case EditorOverlayDock::Top:
            {
                fraction._y = 0.0f;
                break;
            }
            case EditorOverlayDock::Bottom:
            {
                fraction._y = 1.0f;
                break;
            }
            case EditorOverlayDock::Left:
            {
                fraction._x = 0.0f;
                break;
            }
            case EditorOverlayDock::Right:
            {
                fraction._x = 1.0f;
                break;
            }
            case EditorOverlayDock::Free:
            {
                break;
            }
        }
        return float2{ freeSpace._x * fraction._x, freeSpace._y * fraction._y };
    }

    void EditorViewportOverlayLayout::applyDrop( EditorOverlayBarState& state, const float2& position, const float2& barSize, const float2& viewSize, float32 snapDistance )
    {
        const float2  freeSpace = EditorViewportOverlayLayoutInternal::computeFreeSpace( barSize, viewSize );
        const float32 x         = MathUtil::clamp( position._x, 0.0f, freeSpace._x );
        const float32 y         = MathUtil::clamp( position._y, 0.0f, freeSpace._y );
        state._fraction         = float2{ EditorViewportOverlayLayoutInternal::toFraction( x, freeSpace._x ), EditorViewportOverlayLayoutInternal::toFraction( y, freeSpace._y ) };
        // 가장 가까운 가장자리 하나에 붙인다(거리가 같으면 위 · 아래가 먼저 — 가로 바가 흔하다).
        const float32 distances[] = { y, freeSpace._y - y, x, freeSpace._x - x };
        uint32        nearest     = 0;
        for ( uint32 index = 1; index < 4; ++index )
        {
            if ( distances[index] < distances[nearest] )
                nearest = index;
        }
        state._dock = distances[nearest] <= snapDistance ? static_cast<EditorOverlayDock>( nearest + 1 ) : EditorOverlayDock::Free;
    }

    bool EditorViewportOverlayLayout::isVertical( const EditorOverlayBarState& state )
    {
        return state._dock == EditorOverlayDock::Left || state._dock == EditorOverlayDock::Right;
    }

    bool EditorViewportOverlayLayout::saveToFile( const AbsolutePath& absPath ) const
    {
        EditorViewportOverlayFile file;
        file._bars = _bars;
        return JSONSerializer::saveToFile( absPath, &file, *EditorViewportOverlayFile::StaticType() );
    }

    ReadResult EditorViewportOverlayLayout::loadFromFile( const AbsolutePath& absPath )
    {
        EditorViewportOverlayFile file;
        const ReadResult          result = ConfigSubsystem::readConfigFile( file, absPath );
        if ( result != ReadResult::Read )
            return result;
        for ( EditorOverlayBarState& loaded : file._bars )
        {
            loaded._fraction            = float2{ MathUtil::saturate( loaded._fraction._x ), MathUtil::saturate( loaded._fraction._y ) };
            EditorOverlayBarState* pBar = findBar( loaded._id );
            if ( pBar != nullptr )
                *pBar = loaded;
            else
                _bars.push_back( loaded );
        }
        return result;
    }
} // namespace sw::editor

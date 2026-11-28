#include "pch.h"

#include "Editor/Panels/TileMap/Model/TileMapCanvasView.h"

#include "Core/Math/MathUtil.h"

namespace sw::editor
{
    TileMapCanvasView::TileMapCanvasView()
        : _pan{ kMargin, kMargin }
        , _zoom{ 1.0f }
    {
    }

    void TileMapCanvasView::reset()
    {
        _pan  = float2{ kMargin, kMargin };
        _zoom = 1.0f;
    }

    void TileMapCanvasView::applyWheel( float32 wheel, const float2& pointer )
    {
        const float32 oldZoom = _zoom;
        _zoom                 = MathUtil::clamp( _zoom * ( 1.0f + 0.1f * wheel ), kMinZoom, kMaxZoom );
        const float32 ratio   = _zoom / oldZoom;
        _pan._x               = pointer._x - ( pointer._x - _pan._x ) * ratio;
        _pan._y               = pointer._y - ( pointer._y - _pan._y ) * ratio;
    }

    void TileMapCanvasView::applyDrag( const float2& delta )
    {
        _pan._x += delta._x;
        _pan._y += delta._y;
    }
} // namespace sw::editor

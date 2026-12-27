#include "pch.h"

#include "Editor/Viewport/Model/Visualizers/EditorVisualizerToggles.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Viewport/EditorViewportVisualizer.h"

namespace sw::editor
{
    bool EditorVisualizerToggles::isOn( const EditorVisualizerRegistration& registration ) const
    {
        for ( const EditorVisualizerToggle& toggle : _toggles )
        {
            if ( toggle._id == registration._pID )
                return toggle._bOn;
        }
        return registration._bDefaultOn;
    }

    void EditorVisualizerToggles::setOn( const EditorVisualizerRegistration& registration, bool bOn )
    {
        for ( size_t index = 0; index < _toggles.size(); ++index )
        {
            if ( _toggles[index]._id != registration._pID )
                continue;
            if ( bOn == registration._bDefaultOn )
                VectorUtil::removeAt( _toggles, index );
            else
                _toggles[index]._bOn = bOn;
            return;
        }
        if ( bOn != registration._bDefaultOn )
            _toggles.push_back( EditorVisualizerToggle{ registration._pID, bOn } );
    }
} // namespace sw::editor

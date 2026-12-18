#include "pch.h"

#include "Engine/UI/Layout/OverlayPanel.h"

#include "Engine/UI/Layout/UILayoutPass.h"

namespace sw
{
    OverlayPanel::OverlayPanel()
        : PanelWidget{}
    {
    }

    OverlayPanel::~OverlayPanel() = default;

    const TypeInfo* OverlayPanel::getTypeInfo() const
    {
        return StaticType();
    }

    float2 OverlayPanel::computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const
    {
        return UILayoutPass::measureOverlayChildren( *this, context, availableSize );
    }

    void OverlayPanel::arrangeChildren( const UILayoutContext& context, const float2& size )
    {
        for ( uint32 index = 0; index < getChildCount(); ++index )
        {
            arrangeChild( context, *getChild( index ), float2{}, size );
        }
    }
} // namespace sw

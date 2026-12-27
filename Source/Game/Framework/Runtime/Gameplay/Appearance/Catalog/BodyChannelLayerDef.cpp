#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/BodyChannelLayerDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    float32 BodyChannelLayerDef::applyTo( float32 below ) const
    {
        switch ( _blend )
        {
            case BodyChannelBlend::Override:
                return _value;
            case BodyChannelBlend::Additive:
                return below + _value;
            case BodyChannelBlend::Max:
                return MathUtil::max( below, _value );
        }
        return _value;
    }

    void BodyChannelLayerDef::blendLayers( span<const BodyChannelLayerDef> layers, vector<BodyChannelValue>& inoutValues )
    {
        // 안정 정렬 — 같은 우선순위는 적힌 순서를 지킨다(결정적).
        vector<const BodyChannelLayerDef*> sortedList;
        sortedList.reserve( layers.size() );
        for ( const BodyChannelLayerDef& layer : layers )
        {
            sortedList.push_back( &layer );
        }
        VectorUtil::sort<SortStability::Stable>( sortedList, []( const BodyChannelLayerDef* pLhs, const BodyChannelLayerDef* pRhs )
        { return pLhs->_priority < pRhs->_priority; } );
        for ( const BodyChannelLayerDef* pLayer : sortedList )
        {
            BodyChannelValue* pValue = VectorUtil::findBy<&BodyChannelValue::_channel>( inoutValues, pLayer->_name );
            if ( pValue == nullptr )
            {
                inoutValues.push_back( BodyChannelValue{ pLayer->_name, 0.0f } );
                pValue = &inoutValues.back();
            }
            pValue->_value = pLayer->applyTo( pValue->_value );
        }
    }
} // namespace sw

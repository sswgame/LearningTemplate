#include "pch.h"

#include "Editor/Shell/Widgets/PropertyGrid/Model/PropertyGridLayoutCache.h"

#include "Editor/Shell/Widgets/PropertyGrid/Model/PropertyGridFavorites.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    PropertyGridLayoutCache::PropertyGridLayoutCache()  = default;
    PropertyGridLayoutCache::~PropertyGridLayoutCache() = default;

    const PropertyInfo& PropertyGridLayoutCache::getOrCreateElementProperty( const PropertyInfo& containerProp )
    {
        unique_ptr<PropertyInfo>& pElementProp = _elementPropMap[&containerProp];
        if ( pElementProp == nullptr )
            pElementProp = make_unique<PropertyInfo>( PropertyGridLayout::makeElementProperty( containerProp ) );
        return *pElementProp;
    }

    const string& PropertyGridLayoutCache::getOrCreateLabel( const PropertyInfo& prop )
    {
        string& label = _labelMap[&prop];
        if ( label.empty() )
            label = PropertyGridLayout::getPropertyLabel( prop );
        return label;
    }

    const vector<PropertyGridGroup>& PropertyGridLayoutCache::getOrCreateGroups( const TypeInfo& type, const vector<hashed_string>& drawnNames, const EditorListFilter& filter,
                                                                                 string_view filterText, uint32 typeGeneration, bool bMayEvict )
    {
        // 모듈을 다시 올리면 TypeInfo · PropertyInfo 주소가 바뀐다 — 세대가 다르면 지은 것을 모두 버린다(리로드는 프레임 사이라 도는 묶음이 없다).
        if ( typeGeneration != _typeGeneration )
        {
            _slots.clear();
            _elementPropMap.clear();
            _labelMap.clear();
            _typeGeneration = typeGeneration;
        }
        for ( const unique_ptr<Slot>& pSlot : _slots )
        {
            const bool bSameKey = pSlot->_pType == &type && pSlot->_filterText == filterText && pSlot->_drawnNames == drawnNames;
            if ( bSameKey )
                return pSlot->_groupList;
        }

        if ( bMayEvict && _slots.size() >= kMaxSlotCount )
            _slots.clear();
        ++_rebuildCount;
        Slot& slot       = *_slots.emplace_back( make_unique<Slot>() );
        slot._pType      = &type;
        slot._drawnNames = drawnNames;
        slot._filterText = string{ filterText };
        PropertyGridLayout::collectPropertyGroups( type, drawnNames, filter, slot._groupList );
        size_t itemCount = 0;
        for ( const PropertyGridGroup& group : slot._groupList )
        {
            itemCount += group._itemList.size();
        }
        slot._displays.resize( itemCount ); // 줄이 주소를 들므로 채우기 전에 한 번만 잡는다
        size_t displayIndex = 0;
        for ( PropertyGridGroup& group : slot._groupList )
        {
            for ( PropertyGridItem& item : group._itemList )
            {
                PropertyGridDisplay& display = slot._displays[displayIndex++];
                display._unit                = PropertyGridLayout::getDisplayUnit( *item._pProperty );
                display._favoriteKey         = PropertyGridFavorites::makePropertyKey( type, *item._pProperty );
                item._pDisplay               = &display;
            }
        }
        return slot._groupList;
    }
} // namespace sw::editor

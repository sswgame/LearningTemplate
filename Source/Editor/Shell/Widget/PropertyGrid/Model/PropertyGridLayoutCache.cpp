#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayoutCache.h"

#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridFavorites.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    PropertyGridLayoutCache::PropertyGridLayoutCache()  = default;
    PropertyGridLayoutCache::~PropertyGridLayoutCache() = default;

    const PropertyInfo& PropertyGridLayoutCache::getOrCreateElementProperty( const PropertyInfo& containerProp )
    {
        unique_ptr<PropertyInfo>& pElementProp = _mapElementProp[&containerProp];
        if ( pElementProp == nullptr )
            pElementProp = make_unique<PropertyInfo>( PropertyGridLayout::makeElementProperty( containerProp ) );
        return *pElementProp;
    }

    const string& PropertyGridLayoutCache::getOrCreateLabel( const PropertyInfo& prop )
    {
        string& label = _mapLabel[&prop];
        if ( label.empty() )
            label = PropertyGridLayout::getPropertyLabel( prop );
        return label;
    }

    const vector<PropertyGridGroup>& PropertyGridLayoutCache::getOrCreateGroups( const TypeInfo& type, const vector<hashed_string>& listDrawnName, const EditorListFilter& filter,
                                                                                 string_view filterText, uint32 typeGeneration, bool bMayEvict )
    {
        // 모듈을 다시 올리면 TypeInfo · PropertyInfo 주소가 바뀐다 — 세대가 다르면 지은 것을 모두 버린다(리로드는 프레임 사이라 도는 묶음이 없다).
        if ( typeGeneration != _typeGeneration )
        {
            _listSlot.clear();
            _mapElementProp.clear();
            _mapLabel.clear();
            _typeGeneration = typeGeneration;
        }
        for ( const unique_ptr<Slot>& pSlot : _listSlot )
        {
            const bool bSameKey = pSlot->_pType == &type && pSlot->_filterText == filterText && pSlot->_listDrawnName == listDrawnName;
            if ( bSameKey )
                return pSlot->_listGroup;
        }

        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.propertyGrid.buildLayout" ); // 처음 보는 타입 · 검색 글에만 돈다
        if ( bMayEvict && _listSlot.size() >= kMaxSlotCount )
            _listSlot.clear();
        ++_rebuildCount;
        Slot& slot          = *_listSlot.emplace_back( make_unique<Slot>() );
        slot._pType         = &type;
        slot._listDrawnName = listDrawnName;
        slot._filterText    = string{ filterText };
        PropertyGridLayout::collectPropertyGroups( type, listDrawnName, filter, slot._listGroup );
        size_t itemCount = 0;
        for ( const PropertyGridGroup& group : slot._listGroup )
        {
            itemCount += group._listItem.size();
        }
        slot._listDisplay.resize( itemCount ); // 줄이 주소를 들므로 채우기 전에 한 번만 잡는다
        size_t displayIndex = 0;
        for ( PropertyGridGroup& group : slot._listGroup )
        {
            for ( PropertyGridItem& item : group._listItem )
            {
                PropertyGridDisplay& display = slot._listDisplay[displayIndex++];
                display._unit                = PropertyGridLayout::getDisplayUnit( *item._pProperty );
                display._favoriteKey         = PropertyGridFavorites::makePropertyKey( type, *item._pProperty );
                item._pDisplay               = &display;
            }
        }
        return slot._listGroup;
    }
} // namespace sw::editor

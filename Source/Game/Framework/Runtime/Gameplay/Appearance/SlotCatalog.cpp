#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/SlotCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogReadResult.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void SlotCatalog::clear()
    {
        _listSlot.clear();
        _listOccupancy.clear();
    }

    bool SlotCatalog::load( const XMLNode& root, ValidationContext& context, const XMLSourceText& source )
    {
        clear();
        const uint32 errorCountBefore = static_cast<uint32>( context.getIssues().size() );
        (void)AppearanceXMLUtil::reportUnknownAttributes( root, nullptr, 0, context, source._path );
        /** 비공개 목록에 더하므로 함수 안의 형식으로 둔다. */
        struct CatalogReader
        {
            SlotCatalog& _catalog;
            string_view  _sourceName;

            bool readSlot( const XMLNode& node, ValidationContext& context )
            {
                AppearanceSlotDef slot = AppearanceXMLUtil::readProperties<AppearanceSlotDef>( node, context, _sourceName )._value; // 오류는 보고서에 쌓인다
                if ( slot._accept.empty() )                                                                                         // 적지 않으면 슬롯 이름
                    slot._accept = slot._name;
                if ( slot._name.empty() )
                    context.addError( "Appearance.NameEmpty", "%#: <Slot> without a name", _sourceName );
                else if ( _catalog.hasSlot( slot._name ) )
                    context.addError( "Appearance.SlotRepeated", "%#: slot '%#' is declared twice", _sourceName, slot._name.c_str() );
                else
                    _catalog._listSlot.push_back( slot );
                return true;
            }
            bool readOccupancy( const XMLNode& node, ValidationContext& context )
            {
                SlotOccupancyDef occupancy = AppearanceXMLUtil::readProperties<SlotOccupancyDef>( node, context, _sourceName, { "slots" } )._value;
                AppearanceXMLUtil::readNameList( node, "slots", occupancy._listSlot, context );
                if ( occupancy._id.empty() || occupancy._listSlot.size() < 2 )
                    context.addError( "Appearance.OccupancyShape", "%#: <Occupancy> needs an id and at least two slots", _sourceName );
                else if ( _catalog.findOccupancy( occupancy._id ) != nullptr )
                    context.addError( "Appearance.OccupancyRepeated", "%#: occupancy '%#' is declared twice", _sourceName, occupancy._id.c_str() );
                else
                    _catalog._listOccupancy.push_back( occupancy );
                return true;
            }
        };
        using Element                          = XMLCatalogElement<CatalogReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&CatalogReader::readSlot>( "Slot" ),
            Element::of<&CatalogReader::readOccupancy>( "Occupancy" ),
        };
        CatalogReader reader{ *this, source._path };
        (void)XMLCatalogReadResult::readChildren( reader, root, context, kArrElement, source );
        // 슬롯 선언이 점유 그룹보다 뒤에 와도 되도록, 이름 확인은 마지막에 한다.
        for ( const SlotOccupancyDef& occupancy : _listOccupancy )
        {
            for ( const hashed_string& slot : occupancy._listSlot )
            {
                if ( hasSlot( slot ) == false )
                    context.addError( "Appearance.SlotUnknown", "%#: occupancy '%#' names unknown slot '%#'", source._path, occupancy._id.c_str(), slot.c_str() );
            }
        }
        if ( _listSlot.empty() )
            context.addError( "Appearance.SlotTableEmpty", "%#: <SlotCatalog> has no <Slot>", source._path );
        return context.getIssues().size() == errorCountBefore;
    }

    optional<int32> SlotCatalog::findSlotIndex( const hashed_string& slot ) const
    {
        return VectorUtil::findIndexBy<&AppearanceSlotDef::_name, int32>( _listSlot, slot );
    }

    const SlotOccupancyDef* SlotCatalog::findOccupancy( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&SlotOccupancyDef::_id>( _listOccupancy, id );
    }

    string SlotCatalog::makeEquipmentLayout() const
    {
        StringBuilder<constant::buffer::kMax1024> layout;
        for ( const AppearanceSlotDef& slot : _listSlot )
        {
            if ( layout.size() > 0 )
                layout.append( ',' );
            layout.append( slot._name.c_str() );
            if ( slot._accept != slot._name )
                layout.appendFormat( ":%#", slot._accept.c_str() );
        }
        return string( layout.view() );
    }
} // namespace sw

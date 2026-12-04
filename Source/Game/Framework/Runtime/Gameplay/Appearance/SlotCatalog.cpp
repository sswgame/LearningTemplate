#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/SlotCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void SlotCatalog::clear()
    {
        _listSlot.clear();
        _listOccupancy.clear();
    }

    bool SlotCatalog::load( const XMLNode& root, ValidationContext& context, string_view sourceName )
    {
        clear();
        const uint32 errorCountBefore = static_cast<uint32>( context.getIssues().size() );
        (void)AppearanceXMLUtil::reportUnknownAttributes( root, nullptr, 0, context, sourceName );
        for ( XMLNode child = root.findChild(); child; child = child.findNextSibling() )
        {
            if ( child.isNamed( "Slot" ) )
            {
                AppearanceSlotDef slot = AppearanceXMLUtil::readProperties<AppearanceSlotDef>( child, context, sourceName )._value; // 오류는 보고서에 쌓인다
                if ( slot._accept.empty() )                                                                                         // 적지 않으면 슬롯 이름
                    slot._accept = slot._name;
                if ( slot._name.empty() )
                    context.addError( "Appearance.NameEmpty", "%#: <Slot> without a name", sourceName );
                else if ( hasSlot( slot._name ) )
                    context.addError( "Appearance.SlotRepeated", "%#: slot '%#' is declared twice", sourceName, slot._name.c_str() );
                else
                    _listSlot.push_back( slot );
            }
            else if ( child.isNamed( "Occupancy" ) )
            {
                SlotOccupancyDef occupancy = AppearanceXMLUtil::readProperties<SlotOccupancyDef>( child, context, sourceName, { "slots" } )._value;
                AppearanceXMLUtil::readNameList( child, "slots", occupancy._listSlot, context );
                if ( occupancy._id.empty() || occupancy._listSlot.size() < 2 )
                    context.addError( "Appearance.OccupancyShape", "%#: <Occupancy> needs an id and at least two slots", sourceName );
                else if ( findOccupancy( occupancy._id ) != nullptr )
                    context.addError( "Appearance.OccupancyRepeated", "%#: occupancy '%#' is declared twice", sourceName, occupancy._id.c_str() );
                else
                    _listOccupancy.push_back( occupancy );
            }
            else
            {
                AppearanceXMLUtil::reportUnknownChild( root, child, context, sourceName );
            }
        }
        // 슬롯 선언이 점유 그룹보다 뒤에 와도 되도록, 이름 확인은 마지막에 한다.
        for ( const SlotOccupancyDef& occupancy : _listOccupancy )
        {
            for ( const hashed_string& slot : occupancy._listSlot )
            {
                if ( hasSlot( slot ) == false )
                    context.addError( "Appearance.SlotUnknown", "%#: occupancy '%#' names unknown slot '%#'", sourceName, occupancy._id.c_str(), slot.c_str() );
            }
        }
        if ( _listSlot.empty() )
            context.addError( "Appearance.SlotTableEmpty", "%#: <SlotCatalog> has no <Slot>", sourceName );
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

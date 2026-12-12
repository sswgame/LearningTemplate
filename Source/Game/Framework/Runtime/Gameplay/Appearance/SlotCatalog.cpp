#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/SlotCatalog.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void SlotCatalog::clear()
    {
        _slotCatalog.clear();
        _occupancyCatalog.clear();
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
                AppearanceSlotDef slot = GameDataXML::readDef<AppearanceSlotDef>( node, AppearanceXMLUtil::SourceScope( context, _sourceName ) )._value; // 오류는 보고서에 쌓인다
                if ( slot._name.empty() )
                    return true;            // 빠진 이름은 위 읽기가 보고서에 남겼다
                if ( slot._accept.empty() ) // 적지 않으면 슬롯 이름
                    slot._accept = slot._name;
                // 겹친 이름은 더하지 않고 오류로 남는다. 줄은 늘 true 다(오류가 문맥에 남아 로드가 진다).
                (void)GameDataXML::addUnique( slot, AppearanceXMLUtil::SourceScope( context, _sourceName ), _catalog._slotCatalog );
                return true;
            }
            bool readOccupancy( const XMLNode& node, ValidationContext& context )
            {
                SlotOccupancyDef occupancy = GameDataXML::readDef<SlotOccupancyDef>( node, AppearanceXMLUtil::SourceScope( context, _sourceName ), { "slots" } )._value;
                AppearanceXMLUtil::readNameList( node, "slots", occupancy._listSlot, context );
                if ( occupancy._id.empty() || occupancy._listSlot.size() < 2 )
                    context.addError( "Appearance.OccupancyShape", "%#: <Occupancy> needs an id and at least two slots", _sourceName );
                else
                    (void)GameDataXML::addUnique( occupancy, AppearanceXMLUtil::SourceScope( context, _sourceName ), _catalog._occupancyCatalog );
                return true;
            }
        };
        using Element                          = XMLCatalogElement<CatalogReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&CatalogReader::readSlot>( "Slot" ),
            Element::of<&CatalogReader::readOccupancy>( "Occupancy" ),
        };
        CatalogReader reader{ *this, source._path };
        (void)XMLElementReadResult::readChildren( reader, root, context, kArrElement, source );
        // 슬롯 선언이 점유 그룹보다 뒤에 와도 되도록, 이름 확인은 마지막에 한다.
        for ( const SlotOccupancyDef& occupancy : _occupancyCatalog.getAll() )
        {
            for ( const hashed_string& slot : occupancy._listSlot )
            {
                if ( hasSlot( slot ) == false )
                    context.addError( "Appearance.SlotUnknown", "%#: occupancy '%#' names unknown slot '%#'", source._path, occupancy._id.c_str(), slot.c_str() );
            }
        }
        if ( _slotCatalog.isEmpty() )
            context.addError( "Appearance.SlotTableEmpty", "%#: <SlotCatalog> has no <Slot>", source._path );
        return context.getIssues().size() == errorCountBefore;
    }

    string SlotCatalog::makeEquipmentLayout() const
    {
        StringBuilder<constant::buffer::kMax1024> layout;
        for ( const AppearanceSlotDef& slot : _slotCatalog.getAll() )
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

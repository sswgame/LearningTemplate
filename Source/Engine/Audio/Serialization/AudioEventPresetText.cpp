#include "pch.h"

#include "Engine/Audio/Serialization/AudioEventPresetText.h"

#include "Core/String/StringUtil.h"

#include "Engine/Audio/Asset/AudioEventLibrary.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

namespace sw
{
    namespace
    {
        /** @brief 이벤트 프리셋(`_parentEvent`)을 `DataInheritance` 의 입력으로 옮깁니다. 이벤트 하나가 가상의 문서이고 부모는 같은 파일의 이벤트입니다. 값은 풀지 않고 글만 옮겨 적으므로 아래 이름 셋만 본다(값은 `ReflectedXMLFile` 이 펼친 글에서 읽는다). */
        struct AudioEventPresetTextInternal
        {
            static constexpr const utf8* kParentEventAttribute = SW_PROPERTY_NAME_TEXT( AudioEventDef, _parentEvent );
            static constexpr const utf8* kEventListElement     = SW_PROPERTY_NAME_TEXT( AudioEventLibrary, _listEvent );
            static constexpr const utf8* kEventNameAttribute   = SW_PROPERTY_NAME_TEXT( AudioEventDef, _name );

            /**
             * @brief 이벤트 원소를 문서 하나로 씁니다. 부모 표시는 `_base` 로 옮깁니다(파일 상속의 합치기가 목록 원소의 `_base` 를 지우므로 데이터에는 다른 이름으로 적는다).
             * @param bKeepParent false 면 부모 표시를 뺍니다 — 차이를 만들 때 두 이벤트의 칸 값만 맞댄다.
             */
            [[nodiscard]] static string makeEventDocument( const XMLNode& event, bool bKeepParent = true )
            {
                XMLDocument   doc;
                const XMLNode out = doc.appendRoot( event.getName() );
                for ( XMLNode::Attribute attribute = event.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                {
                    const bool bParent     = attribute.isNamed( kParentEventAttribute );
                    const bool bDropParent = bParent && ( bKeepParent == false || StringUtil::isNullOrEmpty( attribute.getValue() ) );
                    if ( bDropParent )
                        continue; // 빈 부모는 부모가 없는 것이다(직렬화기가 빈 칸도 쓴다)
                    out.setAttribute( bParent ? AssetXMLFormat::kBaseAttribute : attribute.getName(), string_view( attribute.getValue() ) );
                }
                for ( const XMLNode child : event.children() )
                {
                    (void)out.appendClone( child );
                }
                return doc.saveToString();
            }

            /** @brief 이벤트 목록에서 이름이 @p name 인 이벤트 원소입니다. 없으면 무효 노드입니다. */
            [[nodiscard]] static XMLNode findEvent( const XMLNode& eventList, string_view name )
            {
                for ( const XMLNode event : eventList.children() )
                {
                    if ( event.getAttributeText( kEventNameAttribute ) == name )
                        return event;
                }
                return {};
            }

            /**
             * @brief 라이브러리 글을 다시 씁니다. 루트 속성 · 이벤트 목록 밖 자식 · 부모 표시가 없는 이벤트는 그대로 옮깁니다.
             * @details 부모 표시(`_parentEvent`)가 있는 이벤트만 @p writePresetEvent( event, outList ) 가 목록에 씁니다. 그것이 false 면 멈추고 false 입니다.
             */
            template <typename TWritePresetEvent>
            [[nodiscard]] static bool rewriteEventList( const XMLNode& root, const TWritePresetEvent& writePresetEvent, string& outText )
            {
                XMLDocument   outDoc;
                const XMLNode outRoot = outDoc.appendRoot( root.getName() );
                for ( XMLNode::Attribute attribute = root.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                {
                    outRoot.setAttribute( attribute.getName(), string_view( attribute.getValue() ) );
                }
                for ( const XMLNode child : root.children() )
                {
                    if ( child.isNamed( kEventListElement ) == false )
                    {
                        (void)outRoot.appendClone( child );
                        continue;
                    }
                    const XMLNode outList = outRoot.appendChild( kEventListElement );
                    for ( const XMLNode event : child.children() )
                    {
                        if ( event.getAttributeText( kParentEventAttribute ).empty() )
                            (void)outList.appendClone( event );
                        else if ( writePresetEvent( event, outList ) == false )
                            return false;
                    }
                }
                outText = outDoc.saveToString();
                return true;
            }

            /** @brief 부모 이벤트를 이름으로 찾아 문서로 돌려줍니다. */
            class EventSource final : public DataInheritanceSource
            {
            public:
                explicit EventSource( const XMLNode& eventList )
                    : DataInheritanceSource{ engine::EngineScopeUtil::getSubsystem<AssetComposition>().findInheritanceMaxDepth() }
                    , _eventList{ eventList }
                {
                }

                [[nodiscard]] bool readText( string_view assetID, string& outText ) override
                {
                    const XMLNode event = findEvent( _eventList, assetID );
                    if ( event.isValid() == false )
                        return false;
                    outText = makeEventDocument( event );
                    return true;
                }

            private:
                XMLNode _eventList;
            };
        };
    } // namespace

    bool AudioEventPresetText::flatten( string_view text, string_view sourceName, string& outText )
    {
        using Internal = AudioEventPresetTextInternal;
        outText.clear();
        if ( text.find( Internal::kParentEventAttribute ) == string_view::npos )
            return true;
        XMLDocument doc;
        if ( doc.parse( text, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "AudioEventLibrary.PresetNotParsed", "%#: %#", sourceName, doc.getLastError() );
            return false;
        }
        const XMLNode               root      = doc.getRoot();
        const XMLNode               eventList = root.findChild( Internal::kEventListElement );
        Internal::EventSource       source{ eventList };
        const DataInheritanceSchema schema = DataInheritanceSchema::makeFromType( *AudioEventDef::StaticType() );

        const auto writeMerged = [&]( const XMLNode& event, const XMLNode& outList ) -> bool
        {
            string entryName{ sourceName };
            entryName += "#";
            entryName += event.getAttributeText( Internal::kEventNameAttribute );
            string      mergedText;
            XMLDocument mergedDoc;
            if ( DataInheritance::flatten( Internal::makeEventDocument( event ), entryName, schema, source, mergedText ) == false || mergedDoc.parse( mergedText, entryName ) == false )
                return false;
            // 합치기가 지운 부모 표시를 다시 단다 — 읽은 이벤트가 부모를 알아야 저장이 차이로 쓴다(`writeDeltas`).
            mergedDoc.getRoot().setAttribute( Internal::kParentEventAttribute, event.getAttributeText( Internal::kParentEventAttribute ) );
            (void)outList.appendClone( mergedDoc.getRoot() );
            return true;
        };
        return Internal::rewriteEventList( root, writeMerged, outText );
    }

    bool AudioEventPresetText::writeDeltas( string_view fullText, string_view fileText, string& outText )
    {
        using Internal = AudioEventPresetTextInternal;
        XMLDocument fullDoc;
        XMLDocument fileDoc;
        if ( fullDoc.parse( fullText, "audio event library" ) == false || fileDoc.parse( fileText, "audio event library" ) == false )
            return false;
        const XMLNode               eventList  = fullDoc.getRoot().findChild( Internal::kEventListElement );
        const DataInheritanceSchema schema     = DataInheritanceSchema::makeFromType( *AudioEventDef::StaticType() );
        const auto                  writeDelta = [&]( const XMLNode& fileEvent, const XMLNode& outList ) -> bool
        {
            const XMLNode     event      = Internal::findEvent( eventList, fileEvent.getAttributeText( Internal::kEventNameAttribute ) );
            const string_view parentName = event.getAttributeText( Internal::kParentEventAttribute );
            const XMLNode     parent     = Internal::findEvent( eventList, parentName );
            if ( parent.isValid() == false )
            {
                SW_LOG_ERROR_ID( "AudioEventLibrary.PresetParentMissing", "Audio event '%#': preset parent '%#' is not in the library", event.getAttributeText( Internal::kEventNameAttribute ), parentName );
                return false;
            }
            string      deltaText;
            XMLDocument deltaDoc;
            if ( DataInheritance::tryMakeDelta( Internal::makeEventDocument( event, false ), Internal::makeEventDocument( parent, false ), schema, parentName, deltaText ) == false || deltaDoc.parse( deltaText, parentName ) == false )
                return false;
            const XMLNode deltaRoot = deltaDoc.getRoot();
            const XMLNode outEvent  = outList.appendChild( event.getName() );
            for ( XMLNode::Attribute attribute = deltaRoot.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
            {
                const bool bBase = attribute.isNamed( AssetXMLFormat::kBaseAttribute );
                outEvent.setAttribute( bBase ? Internal::kParentEventAttribute : attribute.getName(), string_view( attribute.getValue() ) );
            }
            outEvent.setAttribute( Internal::kEventNameAttribute, event.getAttributeText( Internal::kEventNameAttribute ) ); // 이름은 열쇠다 — 부모와 같아도(그럴 수 없지만) 늘 적는다
            for ( const XMLNode element : deltaRoot.children() )
            {
                (void)outEvent.appendClone( element );
            }
            return true;
        };
        return Internal::rewriteEventList( fileDoc.getRoot(), writeDelta, outText );
    }
} // namespace sw

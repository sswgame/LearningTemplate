#include "pch.h"

#include "Engine/Audio/AudioEventLibrary.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Audio/AudioMixerDef.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetTypeRegistrar.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 이벤트 프리셋(`_parentEvent`)을 `DataInheritance` 의 입력으로 옮깁니다. 이벤트 하나가 가상의 문서이고 부모는 같은 파일의 이벤트입니다. 값은 풀지 않고 글만 옮겨 적으므로 아래 이름 셋만 본다(값은 `ReflectedXMLFile` 이 펼친 글에서 읽는다). */
        struct AudioEventLibraryInternal
        {
            static constexpr const utf8* kParentEventAttribute = "_parentEvent";
            static constexpr const utf8* kEventListElement     = "_listEvent";
            static constexpr const utf8* kEventNameAttribute   = "_name";

            /**
             * @brief 이벤트 원소를 문서 하나로 씁니다. 부모 표시는 `_base` 로 옮깁니다(파일 상속의 합치기가 목록 원소의 `_base` 를 지우므로 데이터에는 다른 이름으로 적는다).
             * @param bKeepParent false 면 부모 표시를 뺍니다 — 차이를 만들 때 두 이벤트의 칸 값만 맞댄다.
             */
            [[nodiscard]] static string makeEventDocument( const XMLNode& event, bool bKeepParent = true )
            {
                XMLDocument   doc;
                const XMLNode out = doc.appendRoot( event.getName() );
                for ( XMLAttribute attribute = event.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                {
                    const bool bParent     = attribute.isNamed( kParentEventAttribute );
                    const bool bDropParent = bParent && ( bKeepParent == false || StringUtil::isNullOrEmpty( attribute.getValue() ) );
                    if ( bDropParent )
                        continue; // 빈 부모는 부모가 없는 것이다(직렬화기가 빈 칸도 쓴다)
                    out.setAttribute( bParent ? DataInheritance::kBaseAttribute : attribute.getName(), string_view( attribute.getValue() ) );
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
                for ( XMLAttribute attribute = root.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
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
                    : DataInheritanceSource{ engine::getSubsystem<AssetComposition>().findInheritanceMaxDepth() }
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

            /**
             * @brief `_parentEvent` 가 있는 이벤트를 펼칩니다. 없으면 @p outText 가 비고 글 검색 한 번으로 끝납니다.
             * @details 부모가 같은 글 안에 있어 쿠킹본에서도 그대로 돈다 — 쿠커가 펼치는 것은 파일 `_base` 까지다.
             * @return 없는 부모 · 순환이면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool flattenPresets( string_view text, string_view sourceName, string& outText )
            {
                outText.clear();
                if ( text.find( kParentEventAttribute ) == string_view::npos )
                    return true;
                XMLDocument doc;
                if ( doc.parse( text, sourceName ) == false )
                {
                    SW_LOG_ERROR_ID( "AudioEventLibrary.PresetNotParsed", "%#: %#", sourceName, doc.getLastError() );
                    return false;
                }
                const XMLNode               root      = doc.getRoot();
                const XMLNode               eventList = root.findChild( kEventListElement );
                EventSource                 source{ eventList };
                const DataInheritanceSchema schema = DataInheritanceSchema::makeFromType( *AudioEventDef::StaticType() );

                const auto writeMerged = [&]( const XMLNode& event, const XMLNode& outList ) -> bool
                {
                    string entryName{ sourceName };
                    entryName += "#";
                    entryName += event.getAttributeText( kEventNameAttribute );
                    string      mergedText;
                    XMLDocument mergedDoc;
                    if ( DataInheritance::flatten( makeEventDocument( event ), entryName, schema, source, mergedText ) == false || mergedDoc.parse( mergedText, entryName ) == false )
                        return false;
                    // 합치기가 지운 부모 표시를 다시 단다 — 읽은 이벤트가 부모를 알아야 저장이 차이로 쓴다(`writePresetDeltas`).
                    mergedDoc.getRoot().setAttribute( kParentEventAttribute, event.getAttributeText( kParentEventAttribute ) );
                    (void)outList.appendClone( mergedDoc.getRoot() );
                    return true;
                };
                return rewriteEventList( root, writeMerged, outText );
            }

            /**
             * @brief `flattenPresets` 의 반대입니다. 펼친 라이브러리 글에서 `_parentEvent` 가 있는 이벤트를 그 부모 이벤트(펼친 값)와 다른 칸만 남긴 원소로 바꿉니다.
             * @return 부모 이벤트가 글에 없으면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool writePresetDeltas( string_view fullText, string& outText )
            {
                XMLDocument doc;
                if ( doc.parse( fullText, "audio event library" ) == false )
                    return false;
                const XMLNode               root       = doc.getRoot();
                const XMLNode               eventList  = root.findChild( kEventListElement );
                const DataInheritanceSchema schema     = DataInheritanceSchema::makeFromType( *AudioEventDef::StaticType() );
                const auto                  writeDelta = [&]( const XMLNode& event, const XMLNode& outList ) -> bool
                {
                    const string_view parentName = event.getAttributeText( kParentEventAttribute );
                    const XMLNode     parent     = findEvent( eventList, parentName );
                    if ( parent.isValid() == false )
                    {
                        SW_LOG_ERROR_ID( "AudioEventLibrary.PresetParentMissing", "Audio event '%#': preset parent '%#' is not in the library", event.getAttributeText( kEventNameAttribute ), parentName );
                        return false;
                    }
                    string      deltaText;
                    XMLDocument deltaDoc;
                    if ( DataInheritance::makeDelta( makeEventDocument( event, false ), makeEventDocument( parent, false ), schema, parentName, deltaText ) == false || deltaDoc.parse( deltaText, parentName ) == false )
                        return false;
                    const XMLNode deltaRoot = deltaDoc.getRoot();
                    const XMLNode outEvent  = outList.appendChild( event.getName() );
                    for ( XMLAttribute attribute = deltaRoot.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                    {
                        const bool bBase = attribute.isNamed( DataInheritance::kBaseAttribute );
                        outEvent.setAttribute( bBase ? kParentEventAttribute : attribute.getName(), string_view( attribute.getValue() ) );
                    }
                    outEvent.setAttribute( kEventNameAttribute, event.getAttributeText( kEventNameAttribute ) ); // 이름은 열쇠다 — 부모와 같아도(그럴 수 없지만) 늘 적는다
                    for ( const XMLNode element : deltaRoot.children() )
                    {
                        (void)outEvent.appendClone( element );
                    }
                    return true;
                };
                return rewriteEventList( root, writeDelta, outText );
            }
        };
    } // namespace

    bool AudioEventLibrary::loadFromAsset( const AssetID& assetID )
    {
        return ReflectedXMLFile::loadAsset( assetID, *this, ReflectedXMLReadParams{ nullptr, &AudioEventLibraryInternal::flattenPresets } );
    }

    bool AudioEventLibrary::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return ReflectedXMLFile::loadAssetFromDetachedText( xmlText, sourceName, *this, ReflectedXMLReadParams{ nullptr, &AudioEventLibraryInternal::flattenPresets } );
    }

    void AudioEventLibrary::validate( ValidationContext& context ) const
    {
        AudioMixerDef::validateAttenuations( _listAttenuation, context );
        for ( size_t parameterIndex = 0; parameterIndex < _listParameter.size(); ++parameterIndex )
        {
            const AudioParameterDef& parameter = _listParameter[parameterIndex];
            if ( parameter._name.empty() )
                context.addError( "AudioEventLibrary.ParameterNoName", "parameter %# has no name", parameterIndex );
            if ( VectorUtil::hasLaterDuplicateBy<&AudioParameterDef::_name>( _listParameter, parameterIndex ) )
                context.addError( "AudioEventLibrary.ParameterDeclaredTwice", "parameter '%#' is declared twice", parameter._name.c_str() );
            const bool bRangeOrdered = parameter._minValue <= parameter._defaultValue && parameter._defaultValue <= parameter._maxValue;
            if ( bRangeOrdered == false )
                context.addError( "AudioEventLibrary.ParameterNeedsMinDefault", "parameter '%#' needs min <= default <= max", parameter._name.c_str() );
        }

        for ( size_t eventIndex = 0; eventIndex < _listEvent.size(); ++eventIndex )
        {
            const AudioEventDef& event = _listEvent[eventIndex];
            if ( event._name.empty() )
            {
                context.addError( "AudioEventLibrary.EventNoName", "event %# has no name", eventIndex );
                continue;
            }
            const utf8* pName = event._name.c_str();
            if ( VectorUtil::hasLaterDuplicateBy<&AudioEventDef::_name>( _listEvent, eventIndex ) )
                context.addError( "AudioEventLibrary.EventDeclaredTwice", "event '%#' is declared twice", pName );
            if ( event._parentEvent.empty() == false )
            {
                // 프리셋 사슬은 라이브러리 안에서 끝나야 한다 — 저장이 부모 이벤트와의 차이로 쓰고 읽기가 같은 사슬로 펼친다.
                const AudioEventDef* pParent    = findEvent( event._parentEvent );
                size_t               chainCount = 0;
                while ( pParent != nullptr && pParent != &event )
                {
                    if ( pParent->_parentEvent.empty() || chainCount > _listEvent.size() )
                        break;
                    pParent = findEvent( pParent->_parentEvent );
                    ++chainCount;
                }
                const bool bParentValid = pParent != nullptr && pParent != &event;
                if ( bParentValid == false || chainCount > _listEvent.size() )
                    context.addError( "AudioEventLibrary.EventPresetParentInvalid", "event '%#' has preset parent '%#' that is missing or loops back", pName, event._parentEvent.c_str() );
            }
            if ( event._listClip.empty() )
                context.addError( "AudioEventLibrary.EventNoClips", "event '%#' has no clips", pName );
            bool bHasSubtitle = false;
            bool bHasWeight   = false;
            for ( const AudioClipEntry& clip : event._listClip )
            {
                if ( clip._path.empty() )
                    context.addError( "AudioEventLibrary.EventClipNoPath", "event '%#' has a clip with no path", pName );
                if ( ( MathUtil::isFinite( clip._weight ) && clip._weight >= 0.0f ) == false )
                    context.addError( "AudioEventLibrary.EventClipWeight", "이벤트 '%#' 에 가중치가 음수이거나 유한하지 않은 클립이 있다", pName );
                bHasWeight   = bHasWeight || clip._weight > 0.0f;
                bHasSubtitle = bHasSubtitle || clip._subtitleKey.empty() == false;
            }
            const bool bNoCandidate = bHasWeight == false && event._listClip.empty() == false;
            if ( event._container == AudioContainerKind::Random && bNoCandidate )
                context.addError( "AudioEventLibrary.EventNoWeight", "무작위 이벤트 '%#' 에 가중치가 0 보다 큰 클립이 없다", pName );
            if ( event._subtitleSpeakerKey.empty() == false && bHasSubtitle == false )
                context.addError( "AudioEventLibrary.EventNamesSubtitleSpeaker", "event '%#' names a subtitle speaker but no clip has a subtitle key", pName );
            if ( event._loopMode == LoopMode::PingPong )
                context.addError( "AudioEventLibrary.EventLoopModePingPong", "event '%#' uses PingPong, which audio cannot play", pName );
            if ( event._volumeDbMax < event._volumeDbMin || event._pitchMax < event._pitchMin )
                context.addError( "AudioEventLibrary.EventVolumePitchRange", "event '%#' has a volume or pitch range with max below min", pName );
            for ( const AudioParameterMapping& mapping : event._listParameterMap )
            {
                if ( findParameter( mapping._parameter ) == nullptr )
                    context.addError( "AudioEventLibrary.EventMapsUnknownParameter", "event '%#' maps unknown parameter '%#'", pName, mapping._parameter.c_str() );
                if ( mapping._curve._listKey.empty() || mapping._curve.isSorted() == false )
                    context.addError( "AudioEventLibrary.EventParameterCurveEmpty", "event '%#' parameter curve '%#' is empty or out of order", pName, mapping._parameter.c_str() );
            }
        }
    }

    const AudioEventDef* AudioEventLibrary::findEvent( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AudioEventDef::_name>( _listEvent, name );
    }

    AudioEventDef* AudioEventLibrary::findEvent( const hashed_string& name )
    {
        return VectorUtil::findBy<&AudioEventDef::_name>( _listEvent, name );
    }

    string AudioEventLibrary::saveToString() const
    {
        const string fullText = XMLSerializer::serialize( this, *StaticType() );
        const bool   bPreset  = ContainerUtil::containsIf( _listEvent, []( const AudioEventDef& event )
           { return event._parentEvent.empty() == false; } );
        if ( bPreset == false )
            return fullText;
        string presetText;
        if ( AudioEventLibraryInternal::writePresetDeltas( fullText, presetText ) == false )
            return {}; // 부모 이벤트가 없는 라이브러리다 — 무엇이 없는지는 위가 알렸다
        return presetText;
    }

    bool AudioEventLibrary::saveToAsset( const AbsolutePath& absPath ) const
    {
        if ( ValidationContext::validateAndReport( *this, absPath.str() ) == false )
        {
            SW_LOG_ERROR_ID( "AudioEventLibrary.AudioEventLibraryNot2", "%#: audio event library not saved - it does not pass validation", absPath.str() );
            return false;
        }
        // 변형은 변형으로 저장한다 — 부모와 다른 칸만 쓴다(`ReflectedXMLFile::saveDescAsChild` 와 같은 규칙).
        string existingText;
        string saveText = saveToString();
        if ( saveText.empty() )
            return false; // 프리셋 차이를 쓰지 못했다(`saveToString` 가 알렸다)
        const ReadResult existingRead = FileUtil::readOptionalTextFile( absPath, existingText );
        if ( existingRead == ReadResult::Invalid )
            return false; // 못 읽은 파일을 덮으면 변형의 `_base` 를 잃는다. 이유는 읽기가 남겼다
        if ( existingRead == ReadResult::Read )
        {
            const string baseID = DataInheritance::findBasePath( existingText );
            if ( baseID.empty() == false )
            {
                AudioEventLibrary parent;
                if ( parent.loadFromAsset( AssetID{ baseID } ) == false )
                {
                    DataInheritance::reportBaseNotFound( baseID, absPath.str() );
                    return false;
                }
                return AssetComposer::saveDelta( absPath, saveText, parent.saveToString(), DataInheritanceSchema::makeFromType( *StaticType() ), baseID );
            }
        }
        // 프리셋 차이는 프리셋과 같은 칸을 뺐다 — 빈 칸까지 모두 쓴 펼친 글이 짝이다.
        const string completeText = XMLSerializer::serialize( this, *StaticType(), {}, SerializeContext::deriveFromDefault( SerializePurpose::Authoring ).setWriteEmptyValues( true ) );
        if ( AssetComposer::saveText( absPath, AssetSaveText::makeWithComplete( saveText, completeText ) ) == false )
        {
            SW_LOG_ERROR_ID( "AudioEventLibrary.AudioEventLibraryCould2", "%#: audio event library could not be written to '%#'", absPath.str(), absPath.str() );
            return false;
        }
        return true;
    }

    const AudioParameterDef* AudioEventLibrary::findParameter( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AudioParameterDef::_name>( _listParameter, name );
    }

    const AudioAttenuationDef* AudioEventLibrary::findAttenuation( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AudioAttenuationDef::_name>( _listAttenuation, name );
    }
} // namespace sw

namespace sw
{

    /** @brief 오디오 이벤트 라이브러리 데이터 파일 종류입니다(스키마 테스트가 이 줄로 파일을 읽어 본다). */
    SW_ASSET_TYPE( AudioEventLibrary, AudioEventLibrary::kAssetType.withPathRule( AssetPathRule{ {}, {}, ".audioevents.xml" } ).withLoader( AssetTypeLoader::of<AudioEventLibrary>() ) );
} // namespace sw

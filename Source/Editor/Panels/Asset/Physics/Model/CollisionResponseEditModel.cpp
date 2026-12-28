#include "pch.h"

#include "Editor/Panels/Asset/Physics/Model/CollisionResponseEditModel.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/Asset/CatalogXMLText.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct CollisionResponseEditModelInternal
        {
            // 물리 설정 파일의 칸 이름(반사 에셋이라 멤버 이름을 적는다).
            static constexpr const utf8* kProfileName     = SW_PROPERTY_NAME_TEXT( CollisionProfileDef, _name );
            static constexpr const utf8* kResponseList    = SW_PROPERTY_NAME_TEXT( CollisionProfileDef, _responses );
            static constexpr const utf8* kResponseChannel = SW_PROPERTY_NAME_TEXT( CollisionResponseDef, _channel );
            static constexpr const utf8* kResponseValue   = SW_PROPERTY_NAME_TEXT( CollisionResponseDef, _response );

            /** @brief 이름이 @p elementName 이고 속성 @p attribute 가 @p value 인 원소 번호입니다. @p parent 가 있으면 그 자식만 봅니다. 없으면 비어 있습니다. */
            static optional<int32> findElement( const CatalogXMLText& xml, const optional<int32>& parent, string_view elementName, string_view attribute, string_view value )
            {
                const vector<CatalogXMLElement>& elements = xml.getElements();
                for ( size_t index = 0; index < elements.size(); ++index )
                {
                    const CatalogXMLElement& element      = elements[index];
                    const bool               bOtherParent = parent.has_value() && element._parent != parent;
                    if ( element._name != elementName || bOtherParent )
                        continue;
                    if ( attribute.empty() )
                        return static_cast<int32>( index );
                    const string* pValue = element.findAttributeValue( attribute );
                    if ( pValue != nullptr && *pValue == value )
                        return static_cast<int32>( index );
                }
                return nullopt;
            }
        };
    } // namespace

    CollisionResponseEditModel::CollisionResponseEditModel()
        : _text{}
        , _physicsSettings{}
        , _layers{}
    {
    }

    ToolAssetLoadResult CollisionResponseEditModel::readDocument( string_view path, CollisionResponseDocument& outStaged, string& outStatus ) const
    {
        const optional<DiskPath> diskPath = editor::getSubsystem<AssetPaths>().toDiskPath( path );
        if ( diskPath.has_value() == false || FileUtil::isRegularFile( *diskPath ) == false )
        {
            outStatus = SW_LOCKEY( "EdStatus", "PhysicsSettingsMissing" );
            return ToolAssetLoadResult::Missing;
        }
        string text;
        if ( FileUtil::readTextFile( *diskPath, text ).has_value() == false )
        {
            outStatus = SW_LOCKEY( "EdStatus", "PhysicsSettingsReadFailed" );
            return ToolAssetLoadResult::Malformed;
        }
        expected<CollisionResponseDocument> parsed = parseText( std::move( text ) );
        if ( parsed.has_value() == false )
        {
            outStatus = SW_LOCKEYFORMAT( "EdStatus", "PhysicsSettingsUnreadable", TextArgumentList().addText( "reason", toString( parsed.error() ) ) );
            return ToolAssetLoadResult::Malformed;
        }
        outStaged = std::move( *parsed );
        return ToolAssetLoadResult::Loaded;
    }

    void CollisionResponseEditModel::applyDocument( string_view /*path*/, CollisionResponseDocument&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _text            = std::move( staged._text );
        _physicsSettings = std::move( staged._physicsSettings );
        _layers          = staged._layers;
    }

    expected<CollisionResponseDocument> CollisionResponseEditModel::parseText( string text )
    {
        CollisionResponseDocument document;
        if ( document._physicsSettings.loadFromDetachedText( text ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "The physics settings do not read (see the log)" } );
        document._text   = std::move( text );
        document._layers = document._physicsSettings.makeCollisionLayers();
        return document;
    }

    bool CollisionResponseEditModel::saveDocument( AssetWriter& writer, const DiskPath& diskPath )
    {
        const AssetWriteResult written = writer.writeText( diskPath, _text );
        if ( written == AssetWriteResult::Refused )
        {
            _status = SW_LOCKEY( "EdStatus", "NotSavedReadOnly" );
            return false;
        }
        if ( written == AssetWriteResult::Failed )
        {
            _status = SW_LOCKEY( "EdStatus", "NotSavedWriteFailed" );
            return false;
        }
        _status = SW_LOCKEY( "EdStatus", "Saved" );
        return true;
    }

    bool CollisionResponseEditModel::applyText( string_view text )
    {
        // 읽지 못하면 acceptText 가 원문 · 표를 그대로 둔다. 빈 표로 갈면 저장이 physics_settings.xml 을 비운다.
        if ( acceptText( string( text ) ) )
            return true;
        SW_LOG_ERROR_ID( "CollisionResponseEditModel.UndoSnapshotUnreadable", "Collision response undo snapshot could not be read - the table was left as it is" );
        return false;
    }

    CollisionResponse CollisionResponseEditModel::getResponse( uint32 profileIndex, uint32 channelIndex ) const
    {
        if ( profileIndex >= _physicsSettings._profiles.size() || channelIndex >= _physicsSettings._channelList.size() )
            return CollisionResponse::Ignore;
        return _physicsSettings.getProfileResponse( _physicsSettings._profiles[profileIndex], _physicsSettings._channelList[channelIndex]._name );
    }

    bool CollisionResponseEditModel::isDefaultResponse( uint32 profileIndex, uint32 channelIndex ) const
    {
        if ( profileIndex >= _physicsSettings._profiles.size() || channelIndex >= _physicsSettings._channelList.size() )
            return true;
        const hashed_string& channel = _physicsSettings._channelList[channelIndex]._name;
        for ( const CollisionResponseDef& response : _physicsSettings._profiles[profileIndex]._responses )
        {
            if ( response._channel == channel )
                return false;
        }
        return true;
    }

    bool CollisionResponseEditModel::setResponse( uint32 profileIndex, uint32 channelIndex, CollisionResponse response )
    {
        using Internal      = CollisionResponseEditModelInternal;
        const bool bInRange = profileIndex < _physicsSettings._profiles.size() && channelIndex < _physicsSettings._channelList.size();
        if ( bInRange == false )
            return false;
        const CollisionProfileDef& profile  = _physicsSettings._profiles[profileIndex];
        const CollisionChannelDef& channel  = _physicsSettings._channelList[channelIndex];
        const bool                 bWritten = response != channel._defaultResponse; // 기본과 같은 값은 줄을 두지 않는다
        // 값이 같아도 기본값을 적은 줄이 파일에 남아 있으면 지운다(`resetResponse`).
        const bool bStaleLine = bWritten == false && isDefaultResponse( profileIndex, channelIndex ) == false;
        if ( getResponse( profileIndex, channelIndex ) == response && bStaleLine == false )
            return false;

        CatalogXMLText xml;
        if ( xml.parse( _text ).has_value() == false )
        {
            _status = SW_LOCKEY( "EdStatus", "FileNotWellFormedXML" );
            return false;
        }
        const optional<int32> profileElement = Internal::findElement( xml, nullopt, "CollisionProfileDef", Internal::kProfileName, profile._name.view() );
        if ( profileElement.has_value() == false )
        {
            _status = SW_LOCKEY( "EdStatus", "CollisionProfileNotInFile" );
            return false;
        }
        optional<int32>  elements    = Internal::findElement( xml, profileElement, Internal::kResponseList, {}, {} );
        optional<int32>  lineElement = elements.has_value() ? Internal::findElement( xml, elements, "CollisionResponseDef", Internal::kResponseChannel, channel._name.view() ) : nullopt;
        expected<string> edited      = string{};
        const string     value       = string( getEnumName( response ) ); // 파일에 적는 철자는 반사 열거 이름이다
        if ( lineElement.has_value() )
        {
            edited = bWritten ? CatalogXMLText::setAttributeValue( _text, xml.getElement( *lineElement ), Internal::kResponseValue, value ) : CatalogXMLText::removeElement( _text, xml.getElement( *lineElement ) );
        }
        else
        {
            string text = _text;
            if ( elements.has_value() == false )
            {
                const expected<string> withList = CatalogXMLText::appendChildElement( text, xml.getElement( *profileElement ), xml.getElements(), Internal::kResponseList, {} );
                if ( withList.has_value() == false || xml.parse( *withList ).has_value() == false )
                {
                    _status = SW_LOCKEY( "EdStatus", "CollisionResponseListNotAdded" );
                    return false;
                }
                text     = *withList;
                elements = Internal::findElement( xml, Internal::findElement( xml, nullopt, "CollisionProfileDef", Internal::kProfileName, profile._name.view() ), Internal::kResponseList, {}, {} );
                if ( elements.has_value() == false )
                    return false;
            }
            const vector<CatalogXMLNewAttribute> attributes = {
                CatalogXMLNewAttribute{Internal::kResponseChannel, string( channel._name.view() )},
                CatalogXMLNewAttribute{  Internal::kResponseValue,                          value}
            };
            edited = CatalogXMLText::appendChildElement( text, xml.getElement( *elements ), xml.getElements(), "CollisionResponseDef", attributes );
        }
        if ( edited.has_value() == false || acceptText( std::move( *edited ) ) == false )
        {
            _status = SW_LOCKEY( "EdStatus", "CollisionResponseNotWritten" );
            return false;
        }
        if ( _pEditRecorder != nullptr ) // 테스트는 창구 없이 부른다
            _pEditRecorder->notifyEdited( "Set Collision Response" );
        return true;
    }

    bool CollisionResponseEditModel::parseResponse( string_view text, CollisionResponse& outResponse )
    {
        const optional<CollisionResponse> response = tryParseEnum<CollisionResponse>( StringUtil::trim( text ) );
        if ( response.has_value() == false )
            return false;
        outResponse = *response;
        return true;
    }

    const string& CollisionResponseEditModel::getProjectDocumentPath()
    {
        return editor::getSubsystem<const EngineDefaultAssets>()._physicsSettings.get();
    }

    bool CollisionResponseEditModel::cycleResponse( uint32 profileIndex, uint32 channelIndex )
    {
        const CollisionResponse current = getResponse( profileIndex, channelIndex );
        const CollisionResponse next    = current == CollisionResponse::Block   ? CollisionResponse::Overlap
                                        : current == CollisionResponse::Overlap ? CollisionResponse::Ignore
                                                                                : CollisionResponse::Block;
        return setResponse( profileIndex, channelIndex, next );
    }

    bool CollisionResponseEditModel::resetResponse( uint32 profileIndex, uint32 channelIndex )
    {
        if ( isDefaultResponse( profileIndex, channelIndex ) ) // 범위 밖도 기본으로 답한다
            return false;
        return setResponse( profileIndex, channelIndex, _physicsSettings._channelList[channelIndex]._defaultResponse );
    }

    bool CollisionResponseEditModel::acceptText( string text )
    {
        expected<CollisionResponseDocument> parsed = parseText( std::move( text ) );
        if ( parsed.has_value() == false )
        {
            _status = SW_LOCKEYFORMAT( "EdStatus", "PhysicsSettingsUnreadable", TextArgumentList().addText( "reason", toString( parsed.error() ) ) );
            return false;
        }
        applyDocument( {}, std::move( *parsed ), ToolAssetLoadResult::Loaded );
        return true;
    }
} // namespace sw::editor

#include "pch.h"

#include "Editor/Panels/Physics/Model/CollisionResponseEditModel.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Workspace/Asset/CatalogXMLText.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Content/AssetPaths.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Physics/PhysicsSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct CollisionResponseEditModelInternal
        {
            /** @brief 이름이 @p elementName 이고 속성 @p attribute 가 @p value 인 원소 번호입니다. @p parent 가 있으면 그 자식만 봅니다. 없으면 비어 있습니다. */
            static optional<int32> findElement( const CatalogXMLText& xml, const optional<int32>& parent, string_view elementName, string_view attribute, string_view value )
            {
                const vector<CatalogXMLElement>& listElement = xml.getElements();
                for ( size_t index = 0; index < listElement.size(); ++index )
                {
                    const CatalogXMLElement& element      = listElement[index];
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
            return unexpected( Error{ ErrorKind::InvalidArgument, "The physics settings do not read (see the log)" } );
        document._text   = std::move( text );
        document._layers = document._physicsSettings.makeCollisionLayers();
        return document;
    }

    bool CollisionResponseEditModel::loadText( string_view text )
    {
        return acceptText( string( text ) );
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
        // 읽지 못하면 acceptText 가 원문 · 표를 그대로 둔다. 빈 표로 갈면 저장이 physicssettings.xml 을 비운다.
        if ( acceptText( string( text ) ) )
            return true;
        SW_LOG_ERROR_ID( "CollisionResponseEditModel.UndoSnapshotUnreadable", "Collision response undo snapshot could not be read - the table was left as it is" );
        return false;
    }

    CollisionResponse CollisionResponseEditModel::getResponse( uint32 profileIndex, uint32 channelIndex ) const
    {
        if ( profileIndex >= _physicsSettings._listProfile.size() || channelIndex >= _physicsSettings._listChannel.size() )
            return CollisionResponse::Ignore;
        return _physicsSettings.getProfileResponse( _physicsSettings._listProfile[profileIndex], _physicsSettings._listChannel[channelIndex]._name );
    }

    bool CollisionResponseEditModel::isDefaultResponse( uint32 profileIndex, uint32 channelIndex ) const
    {
        if ( profileIndex >= _physicsSettings._listProfile.size() || channelIndex >= _physicsSettings._listChannel.size() )
            return true;
        const hashed_string& channel = _physicsSettings._listChannel[channelIndex]._name;
        for ( const CollisionResponseDef& response : _physicsSettings._listProfile[profileIndex]._listResponse )
        {
            if ( response._channel == channel )
                return false;
        }
        return true;
    }

    bool CollisionResponseEditModel::setResponse( uint32 profileIndex, uint32 channelIndex, CollisionResponse response )
    {
        using Internal      = CollisionResponseEditModelInternal;
        const bool bInRange = profileIndex < _physicsSettings._listProfile.size() && channelIndex < _physicsSettings._listChannel.size();
        if ( bInRange == false )
            return false;
        const CollisionProfileDef& profile  = _physicsSettings._listProfile[profileIndex];
        const CollisionChannelDef& channel  = _physicsSettings._listChannel[channelIndex];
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
        const optional<int32> profileElement = Internal::findElement( xml, nullopt, "CollisionProfileDef", "_name", profile._name.view() );
        if ( profileElement.has_value() == false )
        {
            _status = SW_LOCKEY( "EdStatus", "CollisionProfileNotInFile" );
            return false;
        }
        optional<int32>  listElement = Internal::findElement( xml, profileElement, "_listResponse", {}, {} );
        optional<int32>  lineElement = listElement.has_value() ? Internal::findElement( xml, listElement, "CollisionResponseDef", "_channel", channel._name.view() ) : nullopt;
        expected<string> edited      = string{};
        const string     value       = string( getEnumName( response ) ); // 파일에 적는 철자는 반사 열거 이름이다
        if ( lineElement.has_value() )
        {
            edited = bWritten ? CatalogXMLText::setAttributeValue( _text, xml.getElement( *lineElement ), "_response", value ) : CatalogXMLText::removeElement( _text, xml.getElement( *lineElement ) );
        }
        else
        {
            string text = _text;
            if ( listElement.has_value() == false )
            {
                const expected<string> withList = CatalogXMLText::appendChildElement( text, xml.getElement( *profileElement ), xml.getElements(), "_listResponse", {} );
                if ( withList.has_value() == false || xml.parse( *withList ).has_value() == false )
                {
                    _status = SW_LOCKEY( "EdStatus", "CollisionResponseListNotAdded" );
                    return false;
                }
                text        = *withList;
                listElement = Internal::findElement( xml, Internal::findElement( xml, nullopt, "CollisionProfileDef", "_name", profile._name.view() ), "_listResponse", {}, {} );
                if ( listElement.has_value() == false )
                    return false;
            }
            const vector<CatalogXMLNewAttribute> listAttribute = {
                CatalogXMLNewAttribute{ "_channel", string( channel._name.view() )},
                CatalogXMLNewAttribute{"_response",                          value}
            };
            edited = CatalogXMLText::appendChildElement( text, xml.getElement( *listElement ), xml.getElements(), "CollisionResponseDef", listAttribute );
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

    const utf8* CollisionResponseEditModel::getProjectDocumentPath()
    {
        return PhysicsSubsystem::kSettingsPath;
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
        return setResponse( profileIndex, channelIndex, _physicsSettings._listChannel[channelIndex]._defaultResponse );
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

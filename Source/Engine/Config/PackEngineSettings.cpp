#include "pch.h"

#include "Engine/Config/PackEngineSettings.h"

#include "Core/File/FileUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    bool PackEngineSettings::loadFromPack( const DataPath& packRoot )
    {
        const expected<string> found = ContentPackManifest::resolveKind( packRoot.get(), constant::path::kGameSettingsKind, {} );
        if ( found.has_value() == false )
        {
            SW_LOG_ERROR_ID( "PackEngineSettings.SettingsNotDeclared", "Pack '%#' has no settings file in its manifest: %# (%#)", packRoot.c_str(), found.error().message(), found.error().detail() );
            return false;
        }
        const string& path = *found;
        string        text;
        if ( AssetIO::readTextAsset( AssetID{ path }, text ) == false )
        {
            SW_LOG_ERROR_ID( "PackEngineSettings.PackSettingsFileCould", "%#: the pack settings file could not be read", path.c_str() );
            return false;
        }
        return loadFromDetachedText( text, path );
    }

    bool PackEngineSettings::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        const string label( sourceName );
        XMLDocument  document;
        if ( document.parse( xmlText, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "PackEngineSettings.ParseFailed", "%#: %#", label.c_str(), document.getLastError().c_str() );
            return false;
        }
        const XMLNode root    = document.getRoot( kRootElementName );
        const XMLNode element = root.isValid() ? root.findChild( kElementName ) : XMLNode{};
        if ( element.isValid() == false )
        {
            SW_LOG_ERROR_ID( "PackSettings.ElementMissing", "%#: <%#><%#> is missing - the pack names its window title and engine settings there", label.c_str(), kRootElementName, kElementName );
            return false;
        }
        // 새 값에 읽어 경로 검사까지 통과해야 옮긴다. 다른 팩의 값이 빈 칸으로 남지 않고, 지면 지금 값이 그대로다.
        PackEngineSettings staged;
        if ( ConfigSubsystem::readConfigXMLElement( &staged, *StaticType(), element, label.c_str() ) == false )
            return false;

        // 경로 칸이 가리키는 파일이 있어야 한다. 이 호스트가 읽지 않는 에셋 종류(전용 서버의 UI 문서)는 팩에 없으므로 보지 않는다.
        // Shipping 은 쿠킹이 팩의 짝을 지킨다(`EngineDefaultAssets::loadFromAsset` 와 같다).
        bool                bComplete = true;
        const hashed_string dataPathType( "DataPath" );
        for ( const PropertyInfo& prop : StaticType()->getPropertiesWithBase() )
        {
            if ( prop._typeName != dataPathType )
                continue;
            const DataPath* pValue    = prop.getValuePointer<DataPath>( &staged );
            const bool      bNotSet   = pValue == nullptr || pValue->isSet() == false;
            const bool      bSkipHost = bNotSet || engine::getSubsystem<AssetPaths>().isExcludedForHost( pValue->get() );
            if ( bSkipHost || AssetIO::hasAsset( AssetID{ pValue->get() } ) )
                continue;
            SW_LOG_ERROR_ID( "PackSettings.FileMissing", "%#: <%# %#> points to '%#', which does not exist", label.c_str(), kElementName, prop._name.c_str(), pValue->c_str() );
            bComplete = false;
        }
        if ( bComplete )
            *this = std::move( staged );
        return bComplete;
    }
} // namespace sw

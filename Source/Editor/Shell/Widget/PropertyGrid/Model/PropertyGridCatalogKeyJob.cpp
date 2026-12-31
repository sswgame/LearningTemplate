#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridCatalogKeyJob.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Cook/DataCatalogKeyTable.h"

#include "Editor/Base/Asset/EditorContentScan.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

namespace sw::editor
{
    optional<vector<string>> PropertyGridCatalogKeyInput::collect( const PropertyGridCatalogKeyInput& input, const StopToken& stopToken )
    {
        vector<EditorAssetIndexEntry> listEntry;
        input._scan.collectEntries( listEntry, stopToken );
        vector<string> listAssetID;
        listAssetID.reserve( listEntry.size() );
        for ( EditorAssetIndexEntry& entry : listEntry )
        {
            listAssetID.push_back( std::move( entry._path ) );
        }
        // 실행의 작업 도메인(`scratch/` — 콘텐츠 트리 밖이라 색인에 없다)도 마운트된 에셋이다: 시나리오가 사본 폴더로 내보낸 프리셋을 고를 수 있어야 한다
        // (언리얼 임시 마운트 지점의 패키지도 에셋 레지스트리에 오른다). 폴더가 없으면 고를 것이 없다.
        vector<AbsolutePath> listScratchFile;
        if ( FileUtil::isFolder( input._scratchFolder ) &&
             EditorContentScan::collectFiles( input._scratchFolder, EditorContentScan::kArrDataXMLExtension, listScratchFile, ScanDepth::Recursive, stopToken ) )
        {
            for ( const AbsolutePath& filePath : listScratchFile )
            {
                listAssetID.push_back( input._scan._pAssetPaths->toAssetID( filePath ) );
            }
        }

        const DataCatalogKeyTarget&              target = *input._pTarget;
        StringBuilder<constant::buffer::kMax128> opening;
        opening.appendFormat( "<%#", target._catalog );
        StringBuilder<constant::buffer::kMax128> entryOpening; // 항목 하나짜리 파일(`collectEntryIDs` 가 루트 이름으로 가린다)
        entryOpening.appendFormat( "<%#", target._entry );
        vector<string> listKeyID;
        for ( const string& assetID : listAssetID )
        {
            if ( stopToken.isStopRequested() )
                return nullopt;
            string     text;
            const bool bTextRead   = EditorContentScan::isDataXMLPath( assetID ) && AssetIO::readTextAsset( AssetID{ assetID }, text );
            const bool bHasTypeTag = bTextRead && ( text.find( opening.view() ) != string::npos || text.find( entryOpening.view() ) != string::npos );
            if ( bHasTypeTag == false )
                continue;
            XMLDocument doc;
            if ( DataDocumentUtil::parseData( doc, text, assetID ) == false )
                continue;
            vector<string_view> listID; // 항목 경로(`Honor/Action`)는 쿠커와 같은 함수가 따라간다
            DataCatalogKeyTable::collectEntryIDs( doc.getRoot(), target, listID );
            for ( const string_view id : listID )
            {
                listKeyID.emplace_back( id );
            }
        }
        VectorUtil::sortUnique( listKeyID );
        return listKeyID;
    }
} // namespace sw::editor

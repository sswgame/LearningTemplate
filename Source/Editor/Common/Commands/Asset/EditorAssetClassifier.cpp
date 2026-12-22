#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorAssetClassifier.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"

#include "Editor/Common/Asset/EditorAssetIndex.h"
#include "Editor/Common/Asset/EditorContentScan.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/HotReload/AssetHotReloadSubsystem.h"

#include "Engine/Data/Content/AssetPaths.h"

namespace sw::editor
{
    namespace
    {
        struct EditorAssetClassifierInternal
        {
            /** @brief 콘텐츠 뿌리 셋(작업 도메인 제외)의 파일을 에셋 id(디스크 표기)로 모읍니다. 콘텐츠 루트가 없으면 빈 목록입니다. */
            static void collectRootSetIDs( const AssetPaths& assetPaths, vector<string>& outListID, const StopToken& stopToken )
            {
                outListID.clear();
                const AbsolutePath& contentFolder = assetPaths.getRootFolderPath();
                if ( contentFolder.empty() )
                    return;
                vector<EditorContentFile> listFile;
                // 검색용 목록이다 — 도중에 멈춘 목록은 훑기가 경로와 함께 알리고, 모은 데까지 쓴다(다음 색인이 다시 훑는다). 옛 작업 도메인 자리의 찌꺼기는 빠진다.
                (void)EditorContentScan::collectRootSetFiles( contentFolder, {}, listFile, stopToken );
                outListID.reserve( listFile.size() );
                for ( const EditorContentFile& file : listFile )
                {
                    string displayID = AssetPaths::toContentAssetID( contentFolder, file._path );
                    if ( displayID.empty() == false )
                        outListID.push_back( std::move( displayID ) );
                }
            }
        };
    } // namespace

    bool EditorAssetClassifier::classifyAsset( string_view displayID, EditorAssetIndexEntry& outEntry )
    {
        // 작업 도메인(시나리오 사본)은 실행마다의 사본이라 목록에 넣지 않는다 — 색인은 그것도 들지만 고를 에셋이 아니다.
        const bool bListed = displayID.empty() == false && AssetPaths::isScratchAssetID( displayID ) == false && AssetPaths::findRootKind( displayID ) != ContentRootKind::Source;
        if ( bListed == false )
            return false;
        const EditorAssetTypeRegistration* pInfo = EditorAssetTypeRegistry::findKindInfoForPath( displayID );
        if ( pInfo == nullptr )
            return false;
        const string assetID = AssetPaths::normalizeAssetID( displayID );
        outEntry._kind       = pInfo->getType();
        outEntry._category   = pInfo->_pDisplayName;
        outEntry._title      = PathText::getFileNamePart( displayID );
        outEntry._detail     = assetID;
        outEntry._path       = assetID;
        return true;
    }

    void EditorAssetClassifier::collectEntries( const AssetPaths& assetPaths, vector<EditorAssetIndexEntry>& outList, const StopToken& stopToken )
    {
        outList.clear();
        vector<string> listID;
        EditorAssetClassifierInternal::collectRootSetIDs( assetPaths, listID, stopToken );
        outList.reserve( listID.size() );
        for ( const string& displayID : listID )
        {
            if ( stopToken.isStopRequested() )
                return;
            EditorAssetIndexEntry entry{};
            if ( classifyAsset( displayID, entry ) )
                outList.push_back( std::move( entry ) );
        }
    }

    void EditorAssetClassifier::collectEntries( const AssetPaths& assetPaths, const EditorAssetIndex& index, vector<EditorAssetIndexEntry>& outList )
    {
        outList.clear();
        if ( assetPaths.getRootFolderPath().empty() )
            return;
        // 색인의 표기(대소문자 그대로)가 곧 에셋 id 다 — 디스크 자리로 다시 잇지 않는다(원본 뿌리 id 는 콘텐츠 루트 아래가 아니다).
        vector<string> listDisplayPath;
        index.collectDisplayPaths( listDisplayPath );
        outList.reserve( listDisplayPath.size() );
        for ( const string& displayPath : listDisplayPath )
        {
            EditorAssetIndexEntry entry{};
            if ( classifyAsset( displayPath, entry ) )
                outList.push_back( std::move( entry ) );
        }
    }

    const EditorAssetIndex* EditorAssetClassifier::findReadyIndex()
    {
        AssetHotReloadSubsystem* const pHotReload = editor::findSubsystem<AssetHotReloadSubsystem>();
        if ( pHotReload == nullptr )
            return nullptr;
        const EditorAssetIndex& index = pHotReload->getReferenceIndex();
        return index.isReady() ? &index : nullptr;
    }

    void EditorAssetClassifier::collectEntriesOnUIThread( const AssetPaths& assetPaths, vector<EditorAssetIndexEntry>& outList )
    {
        const EditorAssetIndex* const pIndex = findReadyIndex();
        if ( pIndex != nullptr )
            collectEntries( assetPaths, *pIndex, outList );
        else
            collectEntries( assetPaths, outList ); // 첫 전체 스캔 전 — 한 번 걷는다
    }

    void EditorAssetClassifier::collectKindCounts( const EditorAssetIndex& index, EditorAssetKindCounts& outCounts )
    {
        vector<string> listDisplayPath;
        index.collectDisplayPaths( listDisplayPath );
        countFiles( listDisplayPath, outCounts );
    }

    void EditorAssetClassifier::countFiles( const vector<string>& listAssetID, EditorAssetKindCounts& outCounts )
    {
        const uint32 kindCount = EditorAssetTypeRegistry::getKindCount();
        outCounts._listKindCount.clear();
        outCounts._listKindCount.reserve( kindCount );
        unordered_map<string, uint32> mapKindRow; // 종류 id → 줄 번호. 에셋마다 종류 열을 훑으면 에셋 수 × 종류 수다(같은 id 는 앞 줄)
        for ( uint32 index = 0; index < kindCount; ++index )
        {
            const EditorAssetTypeRegistration& registration = EditorAssetTypeRegistry::getKindAt( index );
            mapKindRow.emplace( string{ registration.getType().getID() }, index );
            outCounts._listKindCount.push_back( EditorAssetKindCount{ registration.getType(), registration._pBrowserLabel, 0 } );
        }

        for ( const string& assetID : listAssetID )
        {
            if ( AssetPaths::findRootKind( assetID ) == ContentRootKind::Source )
                continue; // 원본과 그 산출물을 두 번 세지 않는다(`classifyAsset` 과 같은 규칙)
            const EditorAssetType kind   = EditorAssetTypeRegistry::findKind( assetID );
            const auto            itKind = ContainerUtil::find( mapKindRow, kind.getID() );
            if ( itKind != mapKindRow.end() )
                ++outCounts._listKindCount[itKind->second]._count;
        }
    }

    void EditorAssetClassifier::collectKindCounts( const AssetPaths& assetPaths, EditorAssetKindCounts& outCounts, const StopToken& stopToken )
    {
        vector<string> listID;
        EditorAssetClassifierInternal::collectRootSetIDs( assetPaths, listID, stopToken ); // 콘텐츠 루트가 없거나 그새 사라졌으면 모든 종류가 0 개다
        countFiles( listID, outCounts );
    }
} // namespace sw::editor

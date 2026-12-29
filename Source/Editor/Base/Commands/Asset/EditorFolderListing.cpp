#include "pch.h"

#include "Editor/Base/Commands/Asset/EditorFolderListing.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Base/Commands/Asset/EditorAssetSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

namespace sw::editor
{
    namespace
    {
        struct EditorFolderListingInternal
        {
            /** @brief 항목 하나를 더합니다. @p bReadOnly 는 나열이 준 읽기 전용 비트다(파일마다 상태를 다시 묻지 않는다, 폴더는 false). */
            static void appendFolderListingEntry( vector<EditorFolderListingEntry>& outList, const AbsolutePath& path, bool bIsFolder, bool bReadOnly, const AssetPaths& assetPaths )
            {
                EditorFolderListingEntry item;
                item._absolutePath = path;
                item._name         = PathUtil::getFileNamePart( item._absolutePath.str() );
                item._bIsFolder    = bIsFolder;
                if ( item._bIsFolder == false )
                {
                    item._extension = PathUtil::getExtension( item._name );
                    item._bReadOnly = bReadOnly;
                }

                // 에셋 id(소문자) — 콘텐츠 루트 아래와 작업 도메인(실행 뿌리 아래 `scratch/`)을 한 규칙으로 푼다(`AssetPaths::toAssetID`, 대소문자는 OS 규칙).
                item._relativePath = assetPaths.toAssetID( item._absolutePath );
                if ( item._relativePath.empty() )
                    item._relativePath = PathUtil::normalizePath( item._name ).str();

                outList.push_back( std::move( item ) );
            }

            /** @brief 훑은 파일들을 항목으로 더합니다. 멈춤 요청이면 그만 더한다. */
            static void appendListedFiles( vector<EditorFolderListingEntry>& outList, const vector<EditorContentFile>& files, const AssetPaths& assetPaths, const StopToken& stopToken )
            {
                for ( const EditorContentFile& file : files )
                {
                    if ( stopToken.isStopRequested() )
                        return;
                    const optional<AbsolutePath> path = AbsolutePath::tryMake( file._path ); // 절대 폴더에서 훑은 경로라 늘 만들어진다
                    if ( path.has_value() )
                        appendFolderListingEntry( outList, *path, false, file._bReadOnly, assetPaths );
                }
            }

            /**
             * @brief 원본 폴더 @p folderAbs(`raw/<폴더>`)의 짝 폴더(id `<폴더>`)에서 산출물 후보를 @p outList 끝에 더합니다. 더했으면 true 입니다.
             * @details 직속만 볼 때는 짝 폴더의 직속 파일, 그리고 직속 폴더 가운데 이 목록의 원본에서 나온 폴더(`a.glb` 의 `a/`)의 하위 파일만 본다. 하위 폴더 원본의 산출물까지 훑으면
             *          원본 도메인 맨 위를 열 때 그 도메인의 산출물 전체를 읽는다. 원본이 아닌 폴더의 목록은 산출물이 이미 제 자리에 있어(팩 포함 원본의 산출물도 원본 곁이다) 여기서 아무것도 하지 않는다.
             */
            static bool appendOutputCandidates( const AssetPaths& assetPaths, const AbsolutePath& folderAbs, const ScanDepth fileDepth, vector<EditorFolderListingEntry>& outList,
                                                const StopToken& stopToken )
            {
                const string folderID = assetPaths.toAssetID( folderAbs );
                if ( folderID.empty() || AssetPaths::findRootType( folderID ) != ContentRootType::Source )
                    return false;
                const string mirrorID = AssetIdentityRules::findImportSourceContentID( folderID );
                if ( mirrorID.empty() )
                    return false; // 도메인 없는 `raw` 는 짝 폴더가 없다
                const AssetIdentityRules& rules     = ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules();
                const AbsolutePath        mirrorAbs = AssetPaths::joinContentPath( assetPaths.getRootFolderPath(), mirrorID );
                // 형식 폴더로 나눈 산출물(모델의 머티리얼 · 클립 · 리그)의 짝 폴더들이다. 직속만 볼 때는 원본 줄기 폴더(`materials/a/`)만 산출물이다.
                vector<AbsolutePath> formatAbsList;
                for ( const string& formatID : rules.makeFormatFolderIDs( mirrorID ) )
                {
                    AbsolutePath formatAbs = AssetPaths::joinContentPath( assetPaths.getRootFolderPath(), formatID );
                    if ( FileUtil::isFolder( formatAbs ) )
                        formatAbsList.push_back( std::move( formatAbs ) );
                }
                const bool bMirror = FileUtil::isFolder( mirrorAbs ); // 클립만 내는 원본의 폴더는 짝 폴더 없이 형식 폴더에만 산출물이 있다

                vector<EditorContentFile> outputs;
                if ( bMirror )
                    (void)EditorContentScan::collectListedFiles( mirrorAbs, fileDepth, outputs, stopToken ); // 표시용 — 멈춘 목록은 collect 가 알린다
                if ( fileDepth == ScanDepth::Recursive )
                {
                    for ( const AbsolutePath& formatAbs : formatAbsList )
                    {
                        (void)EditorContentScan::collectListedFiles( formatAbs, fileDepth, outputs, stopToken );
                    }
                }
                if ( fileDepth == ScanDepth::TopOnly )
                {
                    vector<string> ownIDs;
                    for ( const EditorFolderListingEntry& entry : outList )
                    {
                        if ( entry._bIsFolder == false )
                            ownIDs.push_back( entry._relativePath );
                    }
                    vector<AbsolutePath> outputFolders;
                    vector<string>       outputFolderIDs;
                    vector<size_t>       ownerIndices;
                    if ( bMirror )
                        (void)EditorContentScan::collectFolders( mirrorAbs, outputFolders, ScanDepth::TopOnly );
                    for ( const AbsolutePath& formatAbs : formatAbsList )
                    {
                        (void)EditorContentScan::collectFolders( formatAbs, outputFolders, ScanDepth::TopOnly );
                    }
                    for ( const AbsolutePath& outputFolder : outputFolders )
                    {
                        outputFolderIDs.push_back( assetPaths.toAssetID( outputFolder ) );
                    }
                    rules.matchImportedOutputs( ownIDs, outputFolderIDs, ownerIndices );
                    for ( size_t index = 0; index < outputFolders.size(); ++index )
                    {
                        if ( ownerIndices[index] != AssetIdentityRules::kNoImportedSource )
                            (void)EditorContentScan::collectListedFiles( outputFolders[index], ScanDepth::Recursive, outputs, stopToken );
                    }
                }
                appendListedFiles( outList, outputs, assetPaths, stopToken );
                return outputs.empty() == false;
            }
        };
    } // namespace

    void EditorFolderListing::collectFolderListing( const AssetPaths& assetPaths, const AbsolutePath& folderAbs, vector<EditorFolderListingEntry>& outList, const ScanDepth fileDepth,
                                                    const StopToken& stopToken )
    {
        outList.clear();
        if ( folderAbs.empty() || FileUtil::isFolder( folderAbs ) == false )
            return;

        // 워커(`EditorFolderListingInput::collect`)에서 돈다 — 경로 상태는 부른 쪽이 넘긴 @p assetPaths 다(읽기만 한다).
        vector<AbsolutePath>      folders;
        vector<EditorContentFile> files;
        // 표시용 목록이다(폴더는 위에서 확인했다) — 도중에 멈춘 목록은 collect 가 경로와 함께 알리고, 모은 데까지 보인다.
        (void)EditorContentScan::collectFolders( folderAbs, folders, ScanDepth::TopOnly );
        (void)EditorContentScan::collectListedFiles( folderAbs, fileDepth, files, stopToken );

        for ( const AbsolutePath& folder : folders )
        {
            EditorFolderListingInternal::appendFolderListingEntry( outList, folder, true, false, assetPaths );
        }
        EditorFolderListingInternal::appendListedFiles( outList, files, assetPaths, stopToken );
        if ( stopToken.isStopRequested() )
            return;
        const bool bOutputsAppended = EditorFolderListingInternal::appendOutputCandidates( assetPaths, folderAbs, fileDepth, outList, stopToken );
        // 곁 파일(텍스처 형식 변형 · 파생 데이터, `SW_ASSET_COMPANION`)은 원본 에셋의 일부라 따로 보이지 않는다. 보이면 썸네일 · 열기가 이 플랫폼이 못 읽는
        // 형식(ASTC · ETC2 를 데스크톱 D3D12)을 텍스처로 만들다 실패했다(언리얼 콘텐츠 브라우저도 플랫폼 파생 데이터를 에셋으로 보이지 않는다).
        vector<string> companions;
        for ( const EditorFolderListingEntry& entry : outList )
        {
            if ( entry._bIsFolder == false )
                AssetCompanionRule::appendCompanionPaths( entry._relativePath, companions );
        }
        unordered_set<string> companionSet; // 파일마다 곁 파일 목록을 훑지 않는다(폴더 파일 수 × 곁 파일 후보 수)
        for ( const string& companion : companions )
        {
            companionSet.insert( PathUtil::normalizePath( companion ).str() );
        }
        (void)VectorUtil::removeIf( outList, [&companionSet]( const EditorFolderListingEntry& entry )
        { return entry._bIsFolder == false && ContainerUtil::contains( companionSet, PathUtil::normalizePath( entry._relativePath ).str() ); } );
        if ( bOutputsAppended )
            attachImportedOutputs( ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules(), outList );
    }

    void EditorFolderListing::attachImportedOutputs( const AssetIdentityRules& rules, vector<EditorFolderListingEntry>& inoutList )
    {
        vector<size_t> sourceEntries; // 원본 항목 번호
        vector<size_t> outputEntries; // 산출물 항목 번호
        vector<string> sourceIDs;
        vector<string> outputIDs;
        for ( size_t index = 0; index < inoutList.size(); ++index )
        {
            const EditorFolderListingEntry& entry = inoutList[index];
            if ( entry._bIsFolder )
                continue;
            const bool bCandidate = AssetPaths::findRootType( entry._relativePath ) != ContentRootType::Source; // 원본 폴더 목록에 더한 짝 폴더 파일
            ( bCandidate ? outputEntries : sourceEntries ).push_back( index );
            ( bCandidate ? outputIDs : sourceIDs ).push_back( entry._relativePath );
        }
        vector<size_t> sourceIndices;
        rules.matchImportedOutputs( sourceIDs, outputIDs, sourceIndices );
        for ( size_t outputIndex = 0; outputIndex < outputEntries.size(); ++outputIndex )
        {
            if ( sourceIndices[outputIndex] == AssetIdentityRules::kNoImportedSource )
                continue;
            EditorFolderListingEntry& owner                      = inoutList[sourceEntries[sourceIndices[outputIndex]]];
            inoutList[outputEntries[outputIndex]]._ownerSourceID = owner._relativePath;
            ++owner._subAssetCount;
        }
        // 이 목록의 원본에서 나오지 않은 짝 폴더 파일(손으로 쓴 에셋 · 원본이 지워진 산출물)은 원본 폴더 목록에 보이지 않는다 — 제 폴더를 열면 보인다
        (void)VectorUtil::removeIf( inoutList, []( const EditorFolderListingEntry& entry )
        { return entry._ownerSourceID.empty() && AssetPaths::findRootType( entry._relativePath ) != ContentRootType::Source; } );
    }

    void EditorFolderListing::collectChildFolders( const AbsolutePath& folderAbs, vector<AbsolutePath>& outList )
    {
        outList.clear();
        editor::EditorSubsystem::getSubsystem<EditorAssetSubsystem>().getFolderScanCount().add();
        if ( folderAbs.empty() || FileUtil::isFolder( folderAbs ) == false )
            return;

        // 표시용 목록 — 도중에 멈춘 것은 collectFolders 가 알리고 모은 데까지 보인다.
        (void)EditorContentScan::collectFolders( folderAbs, outList, ScanDepth::TopOnly );
    }
} // namespace sw::editor

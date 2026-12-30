#include "pch.h"

#include "Dev/Tools/Cook/PackPatchBuilder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/Pack/PackChunkManifest.h"
#include "Engine/Data/Content/Pack/PackReader.h"

#include "Foundation/AsyncFile/IContentFileSource.h"

namespace sw
{
    namespace
    {
        struct PackPatchBuilderInternal
        {
            static constexpr string_view kPatchPackPrefix = "patch_";
            static constexpr string_view kPackExtension   = ".pack";

            /** @brief 팩 하나와 그 안의 파일 하나가 전체 가상 경로로 무엇인지입니다. */
            struct Source
            {
                string _fullPath{};
                uint64 _contentHash{ 0 };
                size_t _packIndex{ 0 };
                string _pathInPack{};
            };

            /**
             * @brief 팩 폴더의 도메인 폴더 · `chunks/` 의 팩(`PackFolderLayout`)을 모두 열어 파일마다 전체 경로 · 내용 해시 · 있는 팩을 모읍니다. 패치 목록이 있는 폴더는 거절합니다.
             *        청크 목록 항목은 세지 않는다 — 런타임은 설치된 기본 팩의 목록만 읽고 패치로 바꾸지 않는다.
             *        DLC 팩(AppID > 0)도 뺀다 — 패치 팩에는 AppID 가 없어 바뀐 DLC 파일을 담으면 사지 않은 플레이어에게도 붙는다. DLC 는 그 팩을 다시 구워(`-cook-dlc`) 스토어가 갱신한다.
             *        AppID 가 빠진 DLC 팩은 `PackReader::open` 이 열지 않아 오류로 멈춘다.
             * @param outListReader 연 팩(@p outListPackPath 차례). 바뀐 파일을 쓰는 쪽(`writeChangedFiles`)이 다시 열지 않고 읽는다
             */
            [[nodiscard]] static bool scanPacks( const AbsolutePath& packsFolder, vector<AbsolutePath>& outListPackPath, vector<PackReader>& outListReader, vector<Source>& outListSource )
            {
                outListPackPath.clear();
                outListReader.clear();
                outListSource.clear();
                if ( packsFolder.empty() || FileUtil::isFolder( packsFolder ) == false )
                {
                    SW_LOG_ERROR_ID( "PackPatchBuilder.PackFolderDoesNot", "Pack folder '%#' does not exist", packsFolder.str() );
                    return false;
                }
                vector<AbsolutePath> listFile;
                if ( FileUtil::collectFiles( packsFolder, "", listFile, ScanDepth::TopOnly ) == false )
                {
                    SW_LOG_ERROR_ID( "PackPatchBuilder.PackFolderCouldNot", "Pack folder '%#' could not be listed completely", packsFolder.str() );
                    return false;
                }
                for ( const AbsolutePath& file : listFile )
                {
                    if ( StringUtil::endsWith( file.str(), PackPatchManifest::kExtension, TextCase::IgnoreCase ) )
                    {
                        SW_LOG_ERROR_ID( "PackPatchBuilder.PackFolderHoldsPatch", "Pack folder '%#' holds the patch %# - give the base packs of the build, not a patched install", packsFolder.str(), file.str() );
                        return false;
                    }
                }
                vector<AbsolutePath> listSubFolder{ packsFolder.join( PackFolderLayout::kChunkFolder ) };
                for ( const string& domainFolder : AssetPaths::collectReferenceDomains() )
                {
                    listSubFolder.push_back( packsFolder.join( domainFolder ) );
                }
                vector<AbsolutePath> listFoundPack;
                for ( const AbsolutePath& folder : listSubFolder )
                {
                    if ( FileUtil::isFolder( folder ) && FileUtil::collectFiles( folder, kPackExtension, listFoundPack, ScanDepth::TopOnly ) == false )
                    {
                        SW_LOG_ERROR_ID( "PackPatchBuilder.PackFolderCouldNot", "Pack folder '%#' could not be listed completely", folder.str() );
                        return false;
                    }
                }
                VectorUtil::sort( listFoundPack );
                for ( const AbsolutePath& packPath : listFoundPack )
                {
                    PackReader reader;
                    if ( reader.open( DiskContentFileSource{}, packPath ) == false )
                    {
                        SW_LOG_ERROR_ID( "PackPatchBuilder.PackCouldNotOpened", "Pack '%#' could not be opened", packPath.str() );
                        return false;
                    }
                    if ( reader.getDLCAppID() != 0 )
                        continue;
                    const size_t packIndex = outListPackPath.size(); // 연 팩의 차례와 같다
                    outListPackPath.push_back( packPath );
                    // 도메인은 팩이 적은 마운트 도메인이다(파일 이름에서 추측하면 런타임 마운트와 같은 사실을 따로 셈한다).
                    const string domain = reader.getMountDomain();
                    if ( domain.empty() )
                    {
                        SW_LOG_ERROR_ID( "PackPatchBuilder.PackNoMountDomain", "Pack '%#' has no mount domain - it is a patch pack, give the base packs of the build", outListPackPath[packIndex].str() );
                        return false;
                    }
                    vector<string> listPathInPack;
                    reader.collectAllEntryPaths( listPathInPack );
                    vector<uint8> bytes; // 파일마다 다시 할당하지 않는다(`readFile` 이 비우고 용량은 둔다)
                    for ( const string& pathInPack : listPathInPack )
                    {
                        if ( pathInPack == PackChunkManifest::kEntryName || pathInPack == PackChunkManifest::kSignatureEntryName )
                            continue;
                        if ( reader.readFile( pathInPack, ByteRange::whole(), bytes ) == false )
                        {
                            SW_LOG_ERROR_ID( "PackPatchBuilder.PackCouldNotRead", "Pack '%#' could not read '%#'", outListPackPath[packIndex].str(), pathInPack );
                            return false;
                        }
                        Source source;
                        source._fullPath    = AssetPaths::makeAssetID( domain, pathInPack );
                        source._contentHash = Hash::compute( bytes.data(), bytes.size() );
                        source._packIndex   = packIndex;
                        source._pathInPack  = pathInPack;
                        outListSource.push_back( std::move( source ) );
                    }
                    outListReader.push_back( std::move( reader ) );
                }
                VectorUtil::sort( outListSource, []( const Source& left, const Source& right )
                { return left._fullPath < right._fullPath; } );
                // 정렬한 뒤라 같은 경로는 이웃한다 — 경로마다 맵을 짓지 않고 이웃끼리 견준다.
                for ( size_t sourceIndex = 1; sourceIndex < outListSource.size(); ++sourceIndex )
                {
                    if ( outListSource[sourceIndex]._fullPath == outListSource[sourceIndex - 1]._fullPath )
                    {
                        SW_LOG_ERROR_ID( "PackPatchBuilder.PathMoreOnePack", "Path '%#' is in more than one pack of '%#' - a build lists each path once", outListSource[sourceIndex]._fullPath, packsFolder.str() );
                        return false;
                    }
                }
                return true;
            }

            /** @brief 목록 @p list(`makeBytes` 를 가진 패치 목록 · 빌드 기록)를 @p path 에 바이트로 씁니다. 못 쓰면 false 입니다(로그는 부르는 쪽). */
            template <typename TList>
            [[nodiscard]] static bool writeListFile( const TList& list, const AbsolutePath& path )
            {
                vector<uint8> bytes;
                list.makeBytes( bytes );
                return FileUtil::writeFile( path, bytes ).has_value();
            }

            /** @brief 빌드 기록 @p record 를 @p recordPath 에 씁니다. 못 쓰면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool writeRecord( const PackBuildRecord& record, const AbsolutePath& recordPath )
            {
                if ( writeListFile( record, recordPath ) )
                    return true;
                SW_LOG_ERROR_ID( "PackPatchBuilder.BuildRecordCouldNot", "Build record '%#' could not be written", recordPath.str() );
                return false;
            }

            static vector<PackContentEntry> makeEntries( const vector<Source>& listSource )
            {
                vector<PackContentEntry> listEntry;
                listEntry.reserve( listSource.size() );
                for ( const Source& source : listSource )
                {
                    listEntry.push_back( PackContentEntry{ source._fullPath, source._contentHash } );
                }
                return listEntry;
            }

            /**
             * @brief 패치를 만들 입력(폴더 · 빌드 이름)을 검사하고, 이전 빌드 기록을 읽습니다.
             * @return 입력이 모자라거나, 기록을 읽지 못하거나, 패치 없는 빌드이거나, 새 빌드가 이전 빌드와 같으면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool readPreviousRecord( const PackPatchBuilder::BuildParams& params, PackBuildRecord& outPrevious )
            {
                const bool bMissingParam = params._packsFolder.empty() || params._previousRecordPath.empty() || params._outputFolder.empty();
                if ( bMissingParam )
                {
                    SW_LOG_ERROR_ID( "PackPatchBuilder.MakingPatchNeedsNew", "Making a patch needs the new pack folder, the previous build record and an output folder" );
                    return false;
                }
                if ( PackPatchBuilder::isValidBuildName( params._newBuild ) == false )
                {
                    SW_LOG_ERROR_ID( "PackPatchBuilder.BuildNameNotUsable", "Build name '%#' is not usable - use letters, digits, '.', '_' and '-'", params._newBuild );
                    return false;
                }
                vector<uint8> previousBytes;
                if ( FileUtil::readFile( params._previousRecordPath, previousBytes ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PackPatchBuilder.PreviousBuildRecordCould", "Previous build record '%#' could not be read", params._previousRecordPath.str() );
                    return false;
                }
                if ( outPrevious.readFromBytes( previousBytes.data(), previousBytes.size(), params._previousRecordPath.str() ) == false )
                    return false;
                if ( outPrevious._patching == PackPatchMode::None )
                {
                    SW_LOG_ERROR_ID( "PackPatchBuilder.PreviousBuildRecordSays", "Previous build record '%#' says patching none - a build that takes no patches has no content list to patch from", params._previousRecordPath.str() );
                    return false;
                }
                if ( outPrevious._build == params._newBuild )
                {
                    SW_LOG_ERROR_ID( "PackPatchBuilder.NewBuildSamePrevious", "The new build '%#' is the same as the previous build - a patch goes from one build to another", params._newBuild );
                    return false;
                }
                return true;
            }

            /**
             * @brief 바뀐 파일을 새 빌드의 팩에서 하나씩 읽어 전체 경로로 @p packPath 에 스트림으로 씁니다(경로 해시 순). 팩을 열지 못하거나 파일을 읽지 못하거나
             *        쓰지 못하면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool writeChangedFiles( const PackPatchBuilder::BuildParams& params, const vector<AbsolutePath>& listPackPath, const vector<PackReader>& listReader, const vector<Source>& listSource,
                                                         const PackDelta& delta, const AbsolutePath& packPath, PackStreamWriter::WriteResult& outResult )
            {
                // 경로 해시는 구분자를 접느라 글을 새로 짓는다 — 비교마다 두 번 구하지 않고 경로마다 한 번만 구해 해시 순으로 세운다.
                vector<pair<uint64, const string*>> listChangedPath;
                listChangedPath.reserve( delta._listChangedPath.size() );
                for ( const string& path : delta._listChangedPath )
                {
                    listChangedPath.emplace_back( PackStreamWriter::makePathHash( path ), &path );
                }
                VectorUtil::sort( listChangedPath, []( const pair<uint64, const string*>& left, const pair<uint64, const string*>& right )
                { return left.first < right.first; } );
                // 서명하는 패치는 블록 해시 표를 쓰고 색인 요약을 센다 — 서명이 이 요약에 걸린다(팩을 다시 읽지 않는다).
                PackWriterDesc writerDesc   = params._writerDesc;
                writerDesc._pDigestProvider = params._signer.has_value() ? &params._signer->getProvider() : nullptr;
                PackStreamWriter writer;
                expected<void>   step = writer.open( packPath, writerDesc );
                for ( size_t index = 0; index < listChangedPath.size() && step.has_value(); ++index )
                {
                    const string& changedPath = *listChangedPath[index].second;
                    const Source* pSource     = VectorUtil::findSortedBy<&Source::_fullPath>( listSource, changedPath ); // `scanPacks` 가 전체 경로 순으로 세웠다
                    if ( pSource == nullptr )
                    {
                        SW_LOG_ERROR_ID( "PackPatchBuilder.ChangedPathNotPacks", "Changed path '%#' is not in the packs of '%#' (internal mismatch)", changedPath, params._packsFolder.str() );
                        return false;
                    }
                    const Source&         source = *pSource;
                    vector<uint8>         bytes;
                    PackReader::FileEntry sourceEntry;
                    if ( listReader[source._packIndex].tryGetFileEntry( source._pathInPack, sourceEntry ) == false || listReader[source._packIndex].readFile( source._pathInPack, ByteRange::whole(), bytes ) == false )
                    {
                        SW_LOG_ERROR_ID( "PackPatchBuilder.PackCouldNotRead", "Pack '%#' could not read '%#'", listPackPath[source._packIndex].str(), source._pathInPack );
                        return false;
                    }
                    step = writer.append( changedPath, sourceEntry._storage, std::move( bytes ) ); // 저장 방식은 새 빌드의 팩이 정한 그대로
                }
                const expected<PackStreamWriter::WriteResult> closed = step.has_value() ? writer.close() : expected<PackStreamWriter::WriteResult>( unexpected( step.error() ) );
                if ( closed.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PackPatchBuilder.PatchPackCouldNot", "Patch pack could not be written to '%#': %#", packPath.str(), closed.error() );
                    return false;
                }
                outResult = *closed;
                return true;
            }

            /**
             * @brief 패치 목록에 서명하고(서명자가 있으면) 목록과 새 빌드의 내용 목록을 씁니다. 목록을 쓴 뒤 내용 목록을 쓰지 못하면 목록을 지운다.
             * @return 서명하거나 쓰지 못하면 오류를 남기고 false 입니다. 패치 팩은 부르는 쪽이 지운다.
             */
            [[nodiscard]] static bool signAndWriteLists( const PackPatchBuilder::BuildParams& params, const PackStreamWriter::WriteResult& writeResult, const AbsolutePath& packPath, const AbsolutePath& manifestPath,
                                                         const AbsolutePath& recordPath, const PackBuildRecord& current, PackPatchManifest& inoutManifest )
            {
                // 서명은 쓰기가 센 색인 요약에 건다 — 색인은 블록 요약을 담아 페이로드까지 묶는다. 팩을 다시 읽지 않는다.
                if ( params._signer.has_value() )
                {
                    if ( writeResult._indexDigest.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "PackPatchBuilder.PatchPackNoIndexDigest", "Patch pack '%#' has no index digest to sign", packPath.str() );
                        return false;
                    }
                    if ( PackPatchManifest::sign( params._signer->getProvider(), params._signer->getPrivateKeyPEM().reveal(), *writeResult._indexDigest, inoutManifest ) == false )
                        return false;
                }
                bool bWritten = writeListFile( inoutManifest, manifestPath );
                if ( bWritten && writeListFile( current, recordPath ) == false )
                {
                    (void)FileUtil::removeFile( manifestPath );
                    bWritten = false;
                }
                if ( bWritten == false )
                {
                    SW_LOG_ERROR_ID( "PackPatchBuilder.PatchFilesCouldNot", "Patch files could not be written to '%#'", params._outputFolder.str() );
                    return false;
                }
                return true;
            }
        };
    } // namespace

    string PackPatchBuilder::makePatchPackFileName( string_view build )
    {
        StringBuilder<constant::buffer::kMax128> builder;
        builder.appendFormat( "%#%#%#", PackPatchBuilderInternal::kPatchPackPrefix, build, PackPatchBuilderInternal::kPackExtension );
        return builder.toString();
    }

    string PackPatchBuilder::makeManifestFileName( string_view build )
    {
        StringBuilder<constant::buffer::kMax128> builder;
        builder.appendFormat( "%#%#%#", PackPatchBuilderInternal::kPatchPackPrefix, build, PackPatchManifest::kExtension );
        return builder.toString();
    }

    bool PackDelta::tryCompute( const vector<PackContentEntry>& listBase, const vector<PackContentEntry>& listTarget, PackDelta& outDelta )
    {
        outDelta = PackDelta{};
        unordered_map<PathKey, uint64> mapBase;
        unordered_map<PathKey, uint64> mapTarget;
        if ( PackContentEntry::tryMakePathTable( listBase, "base", mapBase ) == false || PackContentEntry::tryMakePathTable( listTarget, "target", mapTarget ) == false )
            return false;
        for ( const PackContentEntry& entry : listTarget )
        {
            const auto baseIt = mapBase.find( PackContentEntry::makePathKey( entry._path ) );
            if ( baseIt == mapBase.end() || baseIt->second != entry._contentHash )
                outDelta._listChangedPath.push_back( entry._path );
        }
        for ( const PackContentEntry& entry : listBase )
        {
            if ( ContainerUtil::contains( mapTarget, PackContentEntry::makePathKey( entry._path ) ) == false )
                outDelta._listRemovedPath.push_back( entry._path );
        }
        VectorUtil::sort( outDelta._listChangedPath );
        VectorUtil::sort( outDelta._listRemovedPath );
        return true;
    }

    bool PackPatchBuilder::isValidBuildName( string_view build )
    {
        if ( build.empty() )
            return false;
        for ( const utf8 character : build )
        {
            const bool bOtherCharacter = CharUtil::isAlphaNumeric( character ) == false && CharUtil::isAnyOf( character, "._-" ) == false;
            if ( bOtherCharacter )
                return false;
        }
        return build != "." && build != "..";
    }

    bool PackPatchBuilder::collectBuildEntries( const AbsolutePath& packsFolder, vector<PackContentEntry>& outListEntry )
    {
        vector<AbsolutePath>                     listPackPath;
        vector<PackReader>                       listReader;
        vector<PackPatchBuilderInternal::Source> listSource;
        outListEntry.clear();
        if ( PackPatchBuilderInternal::scanPacks( packsFolder, listPackPath, listReader, listSource ) == false )
            return false;
        outListEntry = PackPatchBuilderInternal::makeEntries( listSource );
        return true;
    }

    bool PackPatchBuilder::writeBuildRecord( const AbsolutePath& packsFolder, string_view build, const AbsolutePath& recordPath )
    {
        if ( isValidBuildName( build ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatchBuilder.BuildNameNotUsable", "Build name '%#' is not usable - use letters, digits, '.', '_' and '-'", build );
            return false;
        }
        PackBuildRecord record;
        record._build = string( build );
        if ( collectBuildEntries( packsFolder, record._listEntry ) == false || PackPatchBuilderInternal::writeRecord( record, recordPath ) == false )
            return false;
        SW_LOG_INFO_ID( "PackPatchBuilder.PackBuildRecordBuild", "Pack build record: build %# lists %# files -> %#", build, record._listEntry.size(), recordPath.str() );
        return true;
    }

    bool PackPatchBuilder::writeNoPatchingRecord( const AbsolutePath& recordPath )
    {
        PackBuildRecord record;
        record._patching = PackPatchMode::None;
        if ( PackPatchBuilderInternal::writeRecord( record, recordPath ) == false )
            return false;
        SW_LOG_INFO_ID( "PackPatchBuilder.PackBuildRecordBuild2", "Pack build record: this build takes no patches (patching none) -> %#", recordPath.str() );
        return true;
    }

    bool PackPatchBuilder::makePatch( const BuildParams& params )
    {
        using Internal = PackPatchBuilderInternal;
        PackBuildRecord previous;
        if ( Internal::readPreviousRecord( params, previous ) == false )
            return false;

        vector<AbsolutePath>     listPackPath;
        vector<PackReader>       listReader;
        vector<Internal::Source> listSource;
        if ( Internal::scanPacks( params._packsFolder, listPackPath, listReader, listSource ) == false )
            return false;
        PackBuildRecord current;
        current._build     = params._newBuild;
        current._listEntry = Internal::makeEntries( listSource );
        PackDelta delta;
        if ( PackDelta::tryCompute( previous._listEntry, current._listEntry, delta ) == false )
            return false;
        if ( delta._listChangedPath.empty() && delta._listRemovedPath.empty() )
        {
            SW_LOG_ERROR_ID( "PackPatchBuilder.BuildsSameContentNothing", "Builds '%#' and '%#' have the same content - there is nothing to patch", previous._build, params._newBuild );
            return false;
        }

        PackPatchManifest manifest;
        manifest._fromBuild                                   = previous._build;
        manifest._toBuild                                     = params._newBuild;
        manifest._packFileName                                = makePatchPackFileName( params._newBuild );
        manifest._listRemovedPath                             = delta._listRemovedPath;
        const AbsolutePath                       packPath     = params._outputFolder.join( manifest._packFileName );
        const AbsolutePath                       manifestPath = params._outputFolder.join( makeManifestFileName( params._newBuild ) );
        StringBuilder<constant::buffer::kMax128> recordFileName;
        recordFileName.appendFormat( "%#%#", params._newBuild, PackBuildRecord::kExtension );
        const AbsolutePath            recordPath = params._outputFolder.join( recordFileName.view() );
        PackStreamWriter::WriteResult writeResult;
        if ( Internal::writeChangedFiles( params, listPackPath, listReader, listSource, delta, packPath, writeResult ) == false )
            return false;
        // 팩을 바꿔 끼운 뒤의 실패는 쓴 것을 지운다. 목록 없이 남은 patch_ 팩을 그 폴더째 내보내면 PackManager 가 도메인 팩으로 마운트하려다 Pack.MountDomainMismatch 로 거절한다.
        if ( Internal::signAndWriteLists( params, writeResult, packPath, manifestPath, recordPath, current, manifest ) == false )
        {
            (void)FileUtil::removeFile( packPath );
            return false;
        }
        SW_LOG_INFO_ID( "PackPatchBuilder.PackPatchChangedRemoved", "Pack patch %# -> %#: %# changed, %# removed -> %#", previous._build, params._newBuild, delta._listChangedPath.size(), delta._listRemovedPath.size(), packPath.str() );
        return true;
    }
} // namespace sw

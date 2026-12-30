#include "pch.h"

#include "Engine/Data/Serialization/Reference/AssetIdentityScan.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIDKey.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetScanCache.h"
#include "Engine/Data/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct AssetIdentityScanInternal
        {
            /** @brief @p assetID 가 도메인 뿌리의 리다이렉트 표(`<도메인>/redirects.xml`)이면 true 입니다 — 판정이 그 글을 본다. */
            [[nodiscard]] static bool isRootRedirectTable( string_view assetID )
            {
                return AssetRedirect::isTable( assetID ) && AssetRedirect::makeTableID( assetID ) == assetID;
            }

            /** @brief 훑은 파일 하나입니다. */
            struct ScannedFile
            {
                string       _assetID;
                AbsolutePath _absPath;
                FileStat     _fileStat{};
            };

            /** @brief 파일 목록에서 층을 짓습니다. 한 번 짓고 버린다. */
            class LayerBuilder
            {
            public:
                explicit LayerBuilder( const AssetIdentityRules& rules )
                    : _rules{ rules }
                    , _scan{}
                    , _mapGUIDToEntryIndex{}
                    , _uniqueAssetID{}
                    , _uniqueSourceID{}
                    , _uniqueSidecarID{}
                    , _mapSourceMeta{}
                    , _listOutputRow{}
                    , _listOutputCandidate{}
                {
                }

                AssetIdentityScan build( const vector<AssetIdentityFile>& listFile )
                {
                    vector<const AssetIdentityFile*> listSource;
                    vector<const AssetIdentityFile*> listSidecar;
                    for ( const AssetIdentityFile& file : listFile )
                    {
                        const AssetIdentityType type = _rules.classify( file._assetID );
                        if ( type == AssetIdentityType::Source )
                        {
                            listSource.push_back( &file );
                            _uniqueSourceID.insert( AssetIDKey( file._assetID ) );
                        }
                        else if ( type == AssetIdentityType::Sidecar )
                        {
                            listSidecar.push_back( &file );
                            _uniqueSidecarID.insert( AssetIDKey( file._assetID ) );
                        }
                    }
                    // 순서를 고정한다 — 겹친 GUID 의 어느 쪽이 남는지가 목록 순서에 기대지 않게.
                    sortByAssetID( listSource );
                    sortByAssetID( listSidecar );
                    for ( const AssetIdentityFile* pFile : listSidecar )
                    {
                        addSidecarFile( *pFile );
                    }
                    for ( const AssetIdentityFile* pFile : listSource )
                    {
                        addSourceFile( *pFile );
                    }
                    addOutputs();
                    return std::move( _scan );
                }

            private:
                /** @brief 원본 `.meta` 산출물 표의 한 줄입니다. 서술을 모두 올린 뒤에 올린다. */
                struct OutputRow
                {
                    AssetGUID _guid;
                    string    _assetID;
                    string    _metaID; ///< 줄을 적은 `.meta` 의 에셋 id(자리가 겹치면 이 서술의 결함이다)
                };

                static void sortByAssetID( vector<const AssetIdentityFile*>& inoutListFile )
                {
                    VectorUtil::sort( inoutListFile, []( const AssetIdentityFile* pLeft, const AssetIdentityFile* pRight )
                    { return pLeft->_assetID < pRight->_assetID; } );
                }

                void addIssue( AssetIdentityIssueType type, string_view assetID, string_view otherAssetID = {} )
                {
                    _scan._listIssue.push_back( AssetIdentityIssue{ type, string( assetID ), string( otherAssetID ) } );
                }

                /**
                 * @brief @p guid 를 @p assetID 로 올립니다. GUID 가 이미 있으면 겹침을, 에셋 id 에 이미 다른 정체성이 있으면 줄을 적은 서술 @p metaID 를 결함으로 남기고 올리지 않습니다.
                 * @details 한 에셋 id 에 GUID 가 둘이면 색인 층에 같은 id 가 두 번 들어 엔진 기동이 멈춘다(`AssetIndex::merge`). 먼저 오른 쪽이 이긴다.
                 */
                void registerGUID( const AssetGUID& guid, string_view assetID, string_view metaID )
                {
                    vector<AssetIndexEntry>& listEntry = _scan._layer._listEntry;
                    const auto               found     = _mapGUIDToEntryIndex.find( guid );
                    if ( found != _mapGUIDToEntryIndex.end() )
                    {
                        addIssue( AssetIdentityIssueType::DuplicateGUID, assetID, listEntry[found->second]._assetID );
                        return;
                    }
                    if ( _uniqueAssetID.insert( AssetIDKey( assetID ) ).second == false )
                    {
                        addIssue( AssetIdentityIssueType::InvalidMeta, metaID );
                        return;
                    }
                    _mapGUIDToEntryIndex.emplace( guid, listEntry.size() );
                    listEntry.push_back( AssetIndexEntry{ guid, string( assetID ) } );
                }

                void addSidecarFile( const AssetIdentityFile& file )
                {
                    const string&     assetID  = file._assetID;
                    const string_view sourceID = AssetMeta::getSourcePath( assetID ); // 서술 에셋 id(`a/b.png.meta`)의 원본 에셋 id(`a/b.png`)
                    if ( _rules.classify( sourceID ) != AssetIdentityType::Source )
                    {
                        // 곁의 파일이 정체성을 스스로 드는 종류다(건너뛰는 파일 · 서술의 .meta 는 짝이 아니다)
                        addIssue( AssetIdentityIssueType::OrphanMeta, assetID );
                        return;
                    }
                    AssetMeta                          meta;
                    const optional<AssetGUID>          guid    = meta.parseXML( file._text, assetID );
                    const optional<AssetSourceAddress> address = AssetSourceAddress::tryParse( meta._source );
                    const bool                         bBeside = ContainerUtil::contains( _uniqueSourceID, AssetIDKey( sourceID ) );
                    const bool                         bOrphan = guid.has_value() && address->isStoredExternally() == false && bBeside == false;
                    if ( bOrphan )
                    {
                        addIssue( AssetIdentityIssueType::OrphanMeta, assetID );
                        return;
                    }
                    // 곁에 파일이 있는데 저장소 주소를 적었으면 어느 쪽이 원본인지 둘이 된다 — 고르지 않고 결함이다
                    const bool bNameMismatch = guid.has_value() == false || address->_name != PathUtil::getFileNamePart( sourceID );
                    if ( bNameMismatch || address->isStoredExternally() == bBeside )
                    {
                        addIssue( AssetIdentityIssueType::InvalidMeta, assetID );
                        return;
                    }
                    // 산출물 표의 줄도 정체성이다 — 디스크에 산출물이 있든 없든 줄마다 자리를 정해 올린다. 커밋한 서술이 정본이라 임포트하기 전의 클론에서도 같은 색인 · 같은 결함이 나온다
                    // (유니티 `.meta` 의 하위 에셋 표 자리 — 언리얼 에셋 레지스트리도 패키지 파일이 선언한 하위 객체를 그 패키지 자리로 적는다). 자리를 못 정하거나 이름 · GUID 가 틀린 줄은 서술 전체의 결함이다.
                    vector<string> listRowID;
                    bool           bRowsValid = true;
                    for ( size_t rowIndex = 0; rowIndex < meta._listOutput.size(); ++rowIndex )
                    {
                        const AssetImportOutput& output      = meta._listOutput[rowIndex];
                        const optional<string>   outputID    = _rules.makeOutputID( sourceID, output._name );
                        const bool               bTwice      = meta.findOutputRow( output._name ) != &output; // 같은 이름의 앞 줄이 있다
                        const bool               bNoOwnPlace = outputID.has_value() == false || bTwice;
                        if ( bNoOwnPlace || AssetGUID::tryParse( output._guid ).has_value() == false )
                        {
                            bRowsValid = false;
                            break;
                        }
                        listRowID.push_back( *outputID );
                    }
                    if ( bRowsValid == false )
                    {
                        addIssue( AssetIdentityIssueType::InvalidMeta, assetID );
                        return;
                    }
                    registerGUID( *guid, sourceID, assetID );
                    for ( size_t rowIndex = 0; rowIndex < listRowID.size(); ++rowIndex )
                    {
                        _listOutputRow.push_back( OutputRow{ *AssetGUID::tryParse( meta._listOutput[rowIndex]._guid ), std::move( listRowID[rowIndex] ), assetID } );
                    }
                    _mapSourceMeta.insert_or_assign( AssetIDKey( sourceID ), std::move( meta ) );
                }

                void addSourceFile( const AssetIdentityFile& file )
                {
                    const string& assetID = file._assetID;
                    if ( isRootRedirectTable( assetID ) )
                    {
                        const expected<vector<AssetIdentityRedirect>> listRow = AssetRedirect::parseIdentityRows( file._text, assetID );
                        if ( listRow.has_value() )
                            _scan._layer._listRedirect.insert( _scan._layer._listRedirect.end(), listRow->begin(), listRow->end() );
                        else
                            addIssue( AssetIdentityIssueType::InvalidRedirect, assetID );
                    }
                    if ( ContainerUtil::contains( _uniqueSidecarID, AssetIDKey( AssetMeta::makePath( assetID ) ) ) == false )
                        _listOutputCandidate.push_back( &file );
                }

                /** @brief 임포트 산출물을 올립니다. 서술이 모두 오른 뒤여야 에셋 id 순서와 무관하게 같은 답이 나온다. */
                void addOutputs()
                {
                    // 산출물 자리에 자기 정체성(곁 `.meta`)을 든 파일이 있으면 그 파일이 정체성이고 표 줄은 오르지 않는다(`AssetIdentityRules::hasOwnIdentity`).
                    // 표 줄끼리 겹치는 자리는 그 `.meta` 의 결함이다.
                    (void)VectorUtil::removeIf( _listOutputRow, [this]( const OutputRow& row )
                    { return ContainerUtil::contains( _uniqueAssetID, AssetIDKey( row._assetID ) ); } );
                    for ( const OutputRow& row : _listOutputRow )
                    {
                        registerGUID( row._guid, row._assetID, row._metaID );
                    }
                    vector<AssetIdentityRules::ImportedSource> listSource;
                    for ( const AssetIdentityFile* pCandidate : _listOutputCandidate )
                    {
                        listSource.clear();
                        _rules.collectImportedSources( pCandidate->_assetID, listSource );
                        const AssetIdentityRules::ImportedSource* const pSource = VectorUtil::findIf( listSource, [this]( const AssetIdentityRules::ImportedSource& source )
                        { return ContainerUtil::contains( _mapSourceMeta, AssetIDKey( source._sourceID ) ); } );
                        if ( pSource == nullptr )
                        {
                            addIssue( AssetIdentityIssueType::MissingMeta, pCandidate->_assetID ); // 내는 원본이 없다 — `.meta` 가 빠진 사람이 적는 에셋이거나 원본을 잃은 산출물이다
                            continue;
                        }
                        // 표의 줄은 위에서 이미 올렸다. 줄이 없는 산출물(표를 아직 커밋하지 않은 임포트 · 새 산출물 종류)은 임포트가 그 줄에 적을 값으로 오른다.
                        const AssetMeta&          meta        = _mapSourceMeta.find( AssetIDKey( pSource->_sourceID ) )->second;
                        const optional<AssetGUID> derivedGUID = meta.findOutputGUID( pSource->_outputName );
                        if ( meta.findOutputRow( pSource->_outputName ) == nullptr && derivedGUID.has_value() )
                            registerGUID( *derivedGUID, pCandidate->_assetID, AssetMeta::makePath( pSource->_sourceID ) );
                    }
                }

            private:
                const AssetIdentityRules&            _rules;
                AssetIdentityScan                    _scan;
                unordered_map<AssetGUID, size_t>     _mapGUIDToEntryIndex; ///< GUID → `_scan._layer._listEntry` 의 번호
                unordered_set<AssetIDKey>            _uniqueAssetID;       ///< 층에 오른 에셋 id
                unordered_set<AssetIDKey>            _uniqueSourceID;
                unordered_set<AssetIDKey>            _uniqueSidecarID;
                unordered_map<AssetIDKey, AssetMeta> _mapSourceMeta;       ///< 원본 에셋 id → 그 `.meta`(산출물 표를 본다)
                vector<OutputRow>                    _listOutputRow;       ///< 산출물 표의 줄
                vector<const AssetIdentityFile*>     _listOutputCandidate; ///< 자기 정체성이 없는 파일
            };
        };
    } // namespace

    string AssetIdentityIssue::toString() const
    {
        const utf8*                              pFormat = EnumNameCache::getEnumText( _type );
        StringBuilder<constant::buffer::kMax512> builder;
        if ( _type == AssetIdentityIssueType::DuplicateGUID )
            builder.appendFormat( pFormat, _assetID, _otherAssetID );
        else
            builder.appendFormat( pFormat, _assetID );
        return builder.toString();
    }

    AssetIdentityScan AssetIdentityScan::create( const vector<AssetIdentityFile>& listFile, const AssetIdentityRules& rules )
    {
        return AssetIdentityScanInternal::LayerBuilder{ rules }.build( listFile );
    }

    AssetIdentityScan AssetIdentityScan::run( const AbsolutePath& contentRoot, const AssetIdentityRules& rules, AssetScanCache* pCache )
    {
        using Internal = AssetIdentityScanInternal;
        AssetIdentityScan             scan;
        vector<Internal::ScannedFile> listScanned;
        if ( FileUtil::isFolder( contentRoot ) == false )
        {
            scan._listIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueType::Unreadable, contentRoot.str(), {} } );
            return scan;
        }
        // 작업 도메인(시나리오 · 테스트 사본)은 콘텐츠 도메인이 아니라 들지 않는다 — 원본을 `.meta` 째 복사해 GUID 가 겹친다. 정체성 규칙(`classify`)은 그 안도 보통 에셋으로
        // 본다(사본 안의 가져오기 · 내용 바꾸기가 GUID 를 주고 읽어야 한다 — editor.asset_identity). 원본 폴더가 없는 체크아웃은 그 정체성이 없을 뿐이고, 있는데 읽지 못하면 결함이다.
        for ( const string& domain : AssetPaths::collectContentDomains( contentRoot, { ContentRootType::Authored, ContentRootType::Source, ContentRootType::Development } ) )
        {
            const AbsolutePath domainFolder = AssetPaths::joinContentPath( contentRoot, domain );
            const bool         bListed      = FileUtil::forEachFolderEntry( domainFolder, ScanDepth::Recursive, [&contentRoot, &listScanned]( const FileUtil::FolderEntry& entry )
            {
                if ( entry._bFolder == false )
                    listScanned.push_back( Internal::ScannedFile{ AssetPaths::toContentAssetID( contentRoot, entry._path ), FileUtil::toDiskPath( entry._path ), entry._fileStat } );
                return true;
            } );
            if ( bListed == false )
            {
                scan._listIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueType::Unreadable, domainFolder.str(), {} } );
                return scan;
            }
        }
        vector<AssetIdentityFile>  listFile;
        vector<AssetIdentityIssue> listUnreadable;
        for ( const Internal::ScannedFile& scanned : listScanned )
        {
            const string&           assetID = scanned._assetID;
            const AssetIdentityType type    = rules.classify( assetID );
            if ( type == AssetIdentityType::Skipped )
                continue;
            AssetIdentityFile file{ assetID, {} };
            if ( type == AssetIdentityType::Sidecar || Internal::isRootRedirectTable( assetID ) )
            {
                const vector<uint8>* pCached = pCache != nullptr ? pCache->find( assetID, scanned._fileStat ) : nullptr;
                if ( pCached != nullptr )
                {
                    file._text.assign( pCached->begin(), pCached->end() );
                }
                else if ( FileUtil::readTextFile( scanned._absPath, file._text ).has_value() == false )
                {
                    listUnreadable.push_back( AssetIdentityIssue{ AssetIdentityIssueType::Unreadable, assetID, {} } );
                    continue;
                }
                else if ( pCache != nullptr )
                {
                    pCache->record( assetID, scanned._fileStat, vector<uint8>( file._text.begin(), file._text.end() ) );
                }
            }
            listFile.push_back( std::move( file ) );
        }
        scan                    = create( listFile, rules );
        scan._layer._sourceName = contentRoot.str();
        scan._listIssue.insert( scan._listIssue.begin(), listUnreadable.begin(), listUnreadable.end() );
        return scan;
    }
} // namespace sw

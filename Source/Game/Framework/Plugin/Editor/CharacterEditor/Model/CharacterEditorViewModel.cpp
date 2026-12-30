#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/CharacterEditorViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Animation/AnimationSet.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Character/Fit/FitSolver.h"
#include "Engine/World/Character/Socket/SocketSet.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/CharacterEditorPackData.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/CharacterEditorStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterAppearanceCatalog.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct CharacterEditorViewModelInternal
        {
            static constexpr const utf8* kDefaultPresetName = "MyLook";
            static constexpr const utf8* kDefaultExportID   = "MyCharacter";

            static constexpr CharacterBodyDataFileNames kBodyDataFileNames{};

            static hashed_string findPartName( const FitResult& result, uint32 partIndex )
            {
                return partIndex < result._listPart.size() ? result._listPart[partIndex]._name : hashed_string{};
            }

            /** @brief 푼 결과를 요약합니다. 관통의 부품 번호가 범위 밖이면 빈 이름으로 둡니다. */
            static CharacterEditorViewModel::FitCheckSummary fromResult( const FitResult& result )
            {
                CharacterEditorViewModel::FitCheckSummary summary;
                for ( const FitPartResult& part : result._listPart )
                {
                    CharacterEditorViewModel::FitCheckSummary::PartSummary row;
                    row._name             = part._name;
                    row._triangleCount    = part._triangleCount;
                    row._cutTriangleCount = part._cutTriangleCount;
                    row._cutRatio         = part._triangleCount > 0 ? static_cast<float32>( part._cutTriangleCount ) / static_cast<float32>( part._triangleCount ) : 0.0f;
                    for ( const float3& delta : part._listVertexDelta )
                    {
                        const float32 distance = delta.getLength();
                        if ( distance <= 0.0f )
                            continue;
                        ++row._movedVertexCount;
                        row._maxDelta = MathUtil::max( row._maxDelta, distance );
                    }
                    summary._listPart.push_back( row );
                }
                for ( const FitReport::Penetration& penetration : result._report._listPenetration )
                {
                    CharacterEditorViewModel::FitCheckSummary::PenetrationSummary row;
                    row._partA       = CharacterEditorViewModelInternal::findPartName( result, penetration._partA );
                    row._partB       = CharacterEditorViewModelInternal::findPartName( result, penetration._partB );
                    row._vertexCount = penetration._vertexCount;
                    row._maxDepth    = penetration._maxDepth;
                    row._listPoint   = penetration._listPoint;
                    summary._listPenetration.push_back( row );
                    summary._penetrationVertexCount += penetration._vertexCount;
                    summary._maxPenetrationDepth = MathUtil::max( summary._maxPenetrationDepth, penetration._maxDepth );
                }
                summary._listMessage = result._report._listMessage;
                return summary;
            }
        };
    } // namespace

    CharacterEditorViewModel::CharacterEditorViewModel( AssetWriter& writer, CommandStack& stack, const InteractionDelegate& readInteraction )
        : _sockets{ stack, readInteraction }
        , _skeleton{}
        , _appearance{ stack, readInteraction }
        , _bodyData{ stack, readInteraction }
        , _pReloadWatch{ make_unique<AssetReloadWatch<SocketSet>>() }
        , _fit{}
        , _pItems{}
        , _database{}
        , _presetStore{}
        , _stagedPresets{}
        , _stagedThumbnail{}
        , _writer{ writer }
        , _presetRequest{}
        , _thumbnailRequest{}
        , _paths{}
        , _selectedSocket{}
        , _listClipName{}
        , _selectedClip{}
        , _preview{}
        , _previewReport{}
        , _pack{}
        , _bClipNamesLoaded{ SW_FALSE }
        , _bTypeTableReady{ SW_FALSE }
        , _bDatabaseLoaded{ SW_FALSE }
        , _bHasFit{ SW_FALSE }
        , _bExternalChange{ SW_FALSE }
        , _bPreviewValid{ SW_FALSE }
        , _bPresetsRead{ SW_FALSE }
        , _bSaveAfterRead{ SW_FALSE }
        , _previewRevision{ 0 }
    {
        _paths._presetName = CharacterEditorViewModelInternal::kDefaultPresetName;
        _paths._exportID   = CharacterEditorViewModelInternal::kDefaultExportID;
    }

    CharacterEditorViewModel::~CharacterEditorViewModel() = default;

    void CharacterEditorViewModel::flushEdits()
    {
        _sockets.flushEdit();
        _appearance.flushEdit();
        _bodyData.flushEdits();
    }

    CharacterEditorViewModel::ActivePack CharacterEditorViewModel::ActivePack::read( const string& packRoot, CharacterEditorPackData& outData )
    {
        ActivePack pack{};
        pack._root                 = packRoot;
        const expected<void> path  = GamePackDataUtil::tryMakeTypePath( packRoot, CharacterEditorPackData::kDataType, pack._dataPath );
        const bool           bNone = path.has_value() ? AssetIO::hasAsset( AssetID{ pack._dataPath } ) == false : path.error().type() == Error::Type::NotFound; // 매니페스트가 적지 않았거나 적은 파일이 없다
        if ( bNone )
        {
            pack._result = ReadResult::Missing;
            return pack;
        }
        if ( path.has_value() == false )
        {
            pack._result  = ReadResult::Invalid;
            pack._message = SW_LOCKEYFORMAT( "EdPlugin", "CharEdPackDataNoPath", TextArgumentList().addText( "reason", StringUtil::toString( path.error() ) ) );
            return pack;
        }
        if ( outData.loadFromAsset( AssetID{ pack._dataPath } ) == false )
        {
            pack._result  = ReadResult::Invalid;
            pack._message = SW_LOCKEYFORMAT( "EdPlugin", "CharEdPackDataUnreadable", TextArgumentList().addText( "path", pack._dataPath ) );
            return pack;
        }
        pack._previewPresetID = hashed_string( string_view( outData._previewPresetID ) );
        pack._wipeEvent       = outData._wipeEvent.empty() ? hashed_string{} : hashed_string( string_view( outData._wipeEvent ) );
        pack._result          = ReadResult::Read;
        return pack;
    }

    void CharacterEditorViewModel::ensurePackData()
    {
        const string& packRoot = editor::EditorSubsystem::getSubsystem<const GameConfig>()._packRoot.get();
        if ( _pack._result.has_value() && packRoot == _pack._root )
            return;
        CharacterEditorPackData data;
        _pack = ActivePack::read( packRoot, data );
        if ( _pack._result != ReadResult::Read )
            return;
        _paths._socketPath       = data._socketPath.path();
        _paths._skeletonPath     = data._skeletonPath.path();
        _paths._itemsPath        = data._itemsPath.path();
        _paths._appearanceFolder = data._appearanceFolder.get();
        _paths._animationSet     = data._animationSet.path();
        _paths._rigPath          = data._rigPath.path();
        _bClipNamesLoaded        = SW_FALSE; // 팩 데이터가 바뀌면 클립 목록을 다시 모은다
        _selectedClip            = hashed_string{};
        // 프리셋 내보내기 폴더는 외형 폴더에서 파생한다(기준은 팩 데이터의 외형 폴더 하나).
        const string exportFolder = PathUtil::joinPath( data._appearanceFolder.get(), AppearanceDatabase::kPresetFolder );
        _paths._exportFolder      = string_view( exportFolder );
        MirrorNameRules rules;
        if ( rules.loadFromAsset( AssetID{ data._mirrorNames.get() } ) )
            _sockets.setMirrorRules( rules );
        else
            SW_LOG_ERROR_ID( "CharacterEditorViewModel.MirrorNamesUnreadable", "Mirror name table '%#' could not be loaded - left/right pairs are not found", data._mirrorNames.get() );
    }

    void CharacterEditorViewModel::ensureTypeTable()
    {
        if ( _bTypeTableReady )
            return;
        _bTypeTableReady = SW_TRUE;
        _pReloadWatch->markSeen();
        SocketTypeTable types;
        if ( types.loadDefault() == false )
            SW_LOG_WARNING_ID( "CharacterEditorViewModel.DefaultSocketTypeTable", "Default socket type table could not be loaded - types are not validated" );
        else
            _sockets.setTypeTable( types );
    }

    expected<ReadResult, string> CharacterEditorViewModel::readDocument( string_view path, CharacterSocketDocument& outStaged, string& /*outStatus*/ ) const
    {
        if ( path.empty() )
            return ReadResult::Missing;
        const optional<DiskPath> readPath = editor::EditorSubsystem::getSubsystem<AssetPaths>().findLooseFile( path );
        if ( readPath.has_value() == false )
            return ReadResult::Missing; // 새 소켓 파일 — 저장하면 만든다
        outStaged._baseline.emplace( *readPath );
        if ( _sockets.readFile( *readPath, outStaged._sockets ) )
            return ReadResult::Read;
        return unexpected( SW_LOCKEYFORMAT( "EdPlugin", "CharEdSocketFileUnreadable", TextArgumentList().addText( "path", readPath->str() ) ) );
    }

    void CharacterEditorViewModel::applyDocument( string_view path, CharacterSocketDocument&& staged, ReadResult /*result*/ ) noexcept
    {
        _sockets.applyLoaded( std::move( staged._sockets ) );
        if ( staged._baseline.has_value() )
            _writer.acceptRead( *staged._baseline );
        _paths._socketPath = path;
        _status.clear();
        _selectedSocket  = hashed_string{};
        _bExternalChange = SW_FALSE;
        _pReloadWatch->markSeen();
    }

    bool CharacterEditorViewModel::reloadSocketFile( string_view openPath )
    {
        ensureTypeTable(); // 종류 표 없이 읽으면 모든 type 가 모르는 종류다
        if ( openPath.empty() || editor::EditorSubsystem::getSubsystem<AssetPaths>().findLooseFile( openPath ).has_value() == false )
        {
            _status = SW_LOCKEYFORMAT( "EdPlugin", "CharEdSocketFileMissing", TextArgumentList().addText( "path", openPath ) );
            return false; // 디스크에서 사라진 파일로 열린 표를 비우지 않는다
        }
        return loadDocument( openPath ) == ReadResult::Read;
    }

    void CharacterEditorViewModel::focusSocketFile( string_view assetPath )
    {
        EditorAssetCommands::focusPath( assetPath );
    }

    void CharacterEditorViewModel::pollExternalChange( string_view openPath )
    {
        // 다시 읽은 횟수는 종류 하나가 나눠 쓴다 — 다른 소켓 파일의 다시 읽기와 우리 저장은 내용이 같아 걸리지 않는다.
        if ( _pReloadWatch->takeChanged() && openPath.empty() == false )
        {
            const optional<DiskPath> socketPath = editor::EditorSubsystem::getSubsystem<AssetPaths>().findLooseFile( openPath );
            if ( socketPath.has_value() && _writer.isChangedOnDisk( *socketPath ) )
                _bExternalChange = SW_TRUE;
        }
        if ( _bExternalChange && openPath.empty() )
            _bExternalChange = SW_FALSE; // 연 소켓 파일이 없으면 반영할 모델이 없다
        // 고치지 않은 모델은 바뀐 파일을 바로 다시 읽는다. 읽기가 실패하면 표시가 남고 화면이 다시 읽기 단추를 낸다.
        const bool bCanAutoReload = _bExternalChange && _sockets.isUnsaved() == false;
        if ( bCanAutoReload && reloadSocketFile( openPath ) )
            _bExternalChange = SW_FALSE;
    }

    CharacterEditorViewModel::BodyDataFiles::File::File( CommandStack& stack, const InteractionDelegate& readInteraction )
        : _model{ stack, readInteraction }
        , _openedAsset{}
    {
    }

    CharacterEditorViewModel::BodyDataFiles::BodyDataFiles( CommandStack& stack, const InteractionDelegate& readInteraction )
        : _arrFile{}
    {
        for ( unique_ptr<File>& pFile : _arrFile )
        {
            pFile = make_unique<File>( stack, readInteraction );
        }
    }

    BodyDataEditModel& CharacterEditorViewModel::BodyDataFiles::getModel( const utf8* CharacterBodyDataFileNames::* pFileName )
    {
        return _arrFile[FileRows::getIndex( CharacterEditorViewModelInternal::kBodyDataFileNames, pFileName )]->_model;
    }

    bool CharacterEditorViewModel::BodyDataFiles::isUnsaved() const
    {
        for ( const unique_ptr<File>& pFile : _arrFile )
        {
            if ( pFile->_model.isUnsaved() )
                return true;
        }
        return false;
    }

    uint32 CharacterEditorViewModel::BodyDataFiles::getMaxSerializeMicros() const
    {
        uint32 micros = 0;
        for ( const unique_ptr<File>& pFile : _arrFile )
        {
            micros = MathUtil::max( micros, pFile->_model.getLastSerializeMicros() );
        }
        return micros;
    }

    void CharacterEditorViewModel::BodyDataFiles::flushEdits()
    {
        for ( const unique_ptr<File>& pFile : _arrFile )
        {
            pFile->_model.flushEdit();
        }
    }

    void CharacterEditorViewModel::BodyDataFiles::File::open( string_view assetPath, AssetWriter& writer, string& outStatus )
    {
        if ( assetPath.empty() )
        {
            if ( _model.isUnsaved() == false )
            {
                _model.close();
                _openedAsset.clear();
            }
            return;
        }
        if ( string_view( _openedAsset ) == assetPath )
            return; // 이 id 는 이미 열었거나 열기에 실패했다 — 그리기마다 경로를 풀고 깨진 파일을 다시 읽지 않는다(실패는 `loadAppearanceData` 가 성공한 뒤에 다시 시도한다)
        const optional<DiskPath> diskPath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( assetPath );
        if ( diskPath.has_value() == false )
        {
            _openedAsset = assetPath;
            outStatus    = SW_LOCKEYFORMAT( "EdPlugin", "CharEdBodyDataNoDiskPath", TextArgumentList().addText( "path", assetPath ) );
            return;
        }
        const bool bSameFileOpen = _model.isOpen() && _model.getDiskPath() == *diskPath;
        if ( _model.isUnsaved() || bSameFileOpen )
        {
            if ( bSameFileOpen )
                _openedAsset = assetPath; // 같은 디스크 파일이 다른 id 로 열려 있었다 — 이 id 로 기억한다
            return;                       // 고친 파일은 다시 읽지 않는다 — 같은 파일은 이미 열렸다
        }
        const AssetReadBaseline baseline{ *diskPath };
        _openedAsset = assetPath;
        if ( _model.openFile( *diskPath ) )
            writer.acceptRead( baseline );
        else
            outStatus = _model.getError();
    }

    void CharacterEditorViewModel::BodyDataFiles::open( string_view bodyPartAsset, string_view appearanceFolder, AssetWriter& writer, string& outStatus )
    {
        const span<const utf8* const> listFileName = FileRows::view( CharacterEditorViewModelInternal::kBodyDataFileNames );
        for ( size_t index = 0; index < listFileName.size(); ++index )
        {
            string assetPath;
            if ( listFileName[index] == nullptr )
                assetPath = bodyPartAsset;
            else if ( appearanceFolder.empty() == false )
                assetPath = PathUtil::joinPath( appearanceFolder, listFileName[index] );
            _arrFile[index]->open( assetPath, writer, outStatus );
        }
    }

    expected<void, string> CharacterEditorViewModel::BodyDataFiles::save( AssetWriter& writer, bool& outbAppearanceDataWritten )
    {
        const span<const utf8* const> listFileName = FileRows::view( CharacterEditorViewModelInternal::kBodyDataFileNames );
        expected<void, string>        result{};
        outbAppearanceDataWritten = false;
        for ( size_t index = 0; index < listFileName.size(); ++index )
        {
            BodyDataEditModel& model = _arrFile[index]->_model;
            if ( model.isUnsaved() == false )
                continue;
            if ( model.save( writer ) == false )
            {
                result = unexpected( model.getError() );
                continue;
            }
            outbAppearanceDataWritten = outbAppearanceDataWritten || listFileName[index] != nullptr;
            SW_LOG_INFO_ID( "CharacterEditorViewModel.BodyDataSaved", "Body data file saved to %#", model.getDiskPath().c_str() );
        }
        return result;
    }

    void CharacterEditorViewModel::BodyDataFiles::collectFilesToSave( vector<string>& outListPath ) const
    {
        for ( const unique_ptr<File>& pFile : _arrFile )
        {
            if ( pFile->_model.isUnsaved() && pFile->_model.getDiskPath().empty() == false )
                outListPath.push_back( pFile->_model.getDiskPath().str() );
        }
    }

    void CharacterEditorViewModel::BodyDataFiles::revertToSaved()
    {
        for ( const unique_ptr<File>& pFile : _arrFile )
        {
            if ( pFile->_model.revertToSaved() == false )
                SW_LOG_ERROR_ID( "CharacterEditorViewModel.CharacterEditorBodyDataEdits", "Character Editor: the body data edits could not be discarded - %#", pFile->_model.getError().c_str() );
        }
    }

    void CharacterEditorViewModel::BodyDataFiles::clearFailedFiles()
    {
        for ( const unique_ptr<File>& pFile : _arrFile )
        {
            if ( pFile->_model.isOpen() == false )
                pFile->_openedAsset.clear();
        }
    }

    void CharacterEditorViewModel::openBodyData( const hashed_string& bodyShapesAsset )
    {
        _bodyData.open( bodyShapesAsset.view(), _paths._appearanceFolder, _writer, _status );
    }

    bool CharacterEditorViewModel::saveBodyData( AssetWriter& writer )
    {
        bool                         bAppearanceDataWritten = false;
        const expected<void, string> saved                  = _bodyData.save( writer, bAppearanceDataWritten );
        // 몸 프로필 · 구간은 이 창의 외형 데이터가 읽은 것이다 — 다시 읽어야 미리보기 몸이 새 값을 입는다(채널 매핑은 공유 캐시의 파일 감시가 다시 읽는다).
        // 다른 파일 저장이 실패해도 쓴 파일이 있으면 읽는다(다시 저장할 때 그 파일은 고친 것이 아니라 읽을 계기가 없다).
        if ( bAppearanceDataWritten )
            loadAppearanceData();
        if ( saved.has_value() == false )
            _status = saved.error(); // 다시 읽기가 상태 줄을 비우므로 그 뒤에 남긴다
        return saved.has_value();
    }

    bool CharacterEditorViewModel::saveFiles( AssetWriter& writer )
    {
        _status.clear();
        // 몸 데이터를 먼저 쓴다 — 그 뒤의 다시 읽기가 상태 줄을 비우므로 소켓 실패 사유는 나중에 남긴다
        bool bSaved = _bodyData.isUnsaved() == false || saveBodyData( writer );
        if ( _sockets.isUnsaved() )
        {
            const string_view        socketPath( _paths._socketPath.c_str() );
            const optional<DiskPath> writePath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( socketPath );
            // 경로 칸이 연 문서가 아니면 다른 이름 저장이다 — 그 자리 확인과 열린 경로 옮기기는 패널 기반이 한다(`EditorDocumentPanel::getSaveAssetPath`)
            if ( writePath.has_value() == false || _sockets.saveDocument( writer, *writePath ) == false )
            {
                _status = SW_LOCKEY( "EdPlugin", "CharEdSocketSaveFailed" );
                bSaved  = false;
            }
            else
            {
                SW_LOG_INFO_ID( "CharacterEditorViewModel.SocketFileSaved", "Socket file saved to %#", writePath->c_str() );
            }
        }
        return bSaved;
    }

    void CharacterEditorViewModel::collectFilesToSave( vector<string>& outListAssetID ) const
    {
        if ( _sockets.isUnsaved() )
            outListAssetID.push_back( _paths._socketPath );
        _bodyData.collectFilesToSave( outListAssetID );
    }

    void CharacterEditorViewModel::revert()
    {
        if ( _sockets.isUnsaved() && _sockets.revertToSaved() == false )
            SW_LOG_ERROR_ID( "CharacterEditorViewModel.CharacterEditorSocketEdits", "Character Editor: the socket edits could not be discarded - the saved state did not read back" );
        _bodyData.revertToSaved();
        _selectedSocket = hashed_string{};
        _status.clear();
    }

    void CharacterEditorViewModel::clearSockets()
    {
        _sockets.clear();
        _paths._socketPath = string_view{}; // 칸에 남은 연 문서로 저장하면 그 파일을 빈 표로 덮는다 — 새 자리를 적게 한다
        _selectedSocket    = hashed_string{};
        _status.clear();
    }

    void CharacterEditorViewModel::moveSocketFile( string_view oldPath, string_view newPath )
    {
        if ( string_view( _paths._socketPath.c_str() ) == oldPath )
            _paths._socketPath = newPath;
    }

    void CharacterEditorViewModel::loadSkeleton()
    {
        // 런타임과 같은 공유 캐시의 한 벌을 읽고 편집 문맥의 사본으로 받는다.
        const shared_ptr<const Skeleton> pLoaded = SharedAssetCache<Skeleton>::load( string_view( _paths._skeletonPath.c_str() ) ).snapshot();
        if ( pLoaded == nullptr )
        {
            _status = SW_LOCKEY( "EdPlugin", "CharEdSkeletonUnreadable" );
            return;
        }
        _skeleton = *pLoaded;
        _status.clear();
        vector<hashed_string> listBoneName;
        for ( uint32 index = 0; index < _skeleton.getBoneCount(); ++index )
        {
            listBoneName.push_back( _skeleton.getBone( index )._name );
        }
        _sockets.setBoneNames( listBoneName ); // 이제 소켓 부모 본 이름을 검증한다
    }

    void CharacterEditorViewModel::addSocket( const hashed_string& name )
    {
        const expected<void> added = _sockets.addSocket( name, hashed_string{}, hashed_string{} );
        reportEdit( added );
        if ( added.has_value() )
            _selectedSocket = name;
    }

    void CharacterEditorViewModel::renameSocket( const hashed_string& name, const hashed_string& newName )
    {
        const expected<void> renamed = _sockets.renameSocket( name, newName );
        reportEdit( renamed );
        if ( renamed.has_value() )
            _selectedSocket = newName;
    }

    void CharacterEditorViewModel::mirrorSocket( const hashed_string& name )
    {
        const expected<hashed_string> mirrored = _sockets.mirrorSocket( name );
        if ( mirrored.has_value() == false )
        {
            reportEdit( expected<void>{ unexpected( mirrored.error() ) } );
            return;
        }
        reportEdit( expected<void>{} );
        _selectedSocket = *mirrored;
    }

    void CharacterEditorViewModel::removeSocket( const hashed_string& name )
    {
        reportEdit( _sockets.removeSocket( name ) );
        _selectedSocket = hashed_string{};
    }

    void CharacterEditorViewModel::loadAppearanceData()
    {
        // 못 읽으면 앞에서 읽은 데이터 · 아이템 카탈로그를 그대로 둔다(데이터가 아이템을 가리키므로 아이템도 성공할 때만 바꾼다). 언리얼 재가져오기 실패가 옛 에셋을 남기는 것과 같다.
        SharedAssetRef<ItemCatalog> pItems = SharedAssetCache<ItemCatalog>::load( string_view( _paths._itemsPath.c_str() ) );
        if ( pItems == nullptr )
        {
            _status = SW_LOCKEY( "EdPlugin", "CharEdItemsUnreadable" );
            return;
        }
        if ( _database.loadFromFolder( string_view( _paths._appearanceFolder.c_str() ), *pItems ) == false )
        {
            _status = SW_LOCKEYFORMAT( "EdPlugin", "CharEdAppearanceDataErrors", TextArgumentList().addText( "issues", _database.getLoadIssues().joinMessages() ) );
            return;
        }
        _pItems = std::move( pItems );
        _status.clear();
        _bPreviewValid   = SW_FALSE;
        _bDatabaseLoaded = SW_TRUE;
        _bodyData.clearFailedFiles(); // 다음 그리기에서 다시 연다
    }

    CharacterEditorStoreSubsystem* CharacterEditorViewModel::findLocalStore()
    {
        CharacterEditorStoreSubsystem* const pStore = editor::EditorSubsystem::findSubsystem<CharacterEditorStoreSubsystem>(); // 열지 못했으면 없다(오류 로그가 남았다)
        if ( pStore == nullptr )
            _status = SW_LOCKEY( "EdPlugin", "CharEdLocalStoreClosed" );
        return pStore;
    }

    void CharacterEditorViewModel::loadPresets()
    {
        if ( isPresetRequestPending() )
        {
            _status = SW_LOCKEY( "EdPlugin", "CharEdPresetRequestRunning" );
            return;
        }
        CharacterEditorStoreSubsystem* const pStore = findLocalStore();
        if ( pStore == nullptr )
            return;
        _presetRequest = pStore->getChannel().submitRead( CharacterEditorStoreSubsystem::kPresetSlot, LocalStoreSeal::None, // 쓰기가 기본 선택(None)으로 쓴다
                                                          SW_DELEGATE_METHOD( LocalStoreChannel::CompletionFunction, &CharacterEditorViewModel::onPresetsRead, this ) );
        _status        = SW_LOCKEY( "EdPlugin", "CharEdPresetsLoading" );
    }

    void CharacterEditorViewModel::onPresetsRead( const LocalStoreCompletion& completion )
    {
        const bool bSave = _bSaveAfterRead == SW_TRUE;
        const bool bNone = completion._result == LocalStoreResult::NotFound;
        const bool bRead = completion._result == LocalStoreResult::Ok &&
                           _presetStore.loadFromDetachedText( StringUtil::viewBytes( completion._bytes ) );
        _bSaveAfterRead  = SW_FALSE;
        _bPresetsRead    = bNone || bRead ? SW_TRUE : SW_FALSE; // 읽지 못한 슬롯은 덮어쓰지 않는다
        if ( bNone )
            _presetStore.clear();
        if ( _bPresetsRead == SW_FALSE )
            _status = SW_LOCKEY( "EdPlugin", "CharEdPresetSlotUnreadable" );
        else if ( bSave )
            writeSelectionAsPreset();
        else if ( bNone )
            _status = SW_LOCKEY( "EdPlugin", "CharEdNoPresetsYet" );
        else
            _status.clear();
    }

    void CharacterEditorViewModel::savePreset()
    {
        const string_view name{ _paths._presetName.c_str() };
        if ( name.empty() || isPresetRequestPending() )
        {
            _status = name.empty() ? SW_LOCKEY( "EdPlugin", "CharEdPresetNeedsName" ) : SW_LOCKEY( "EdPlugin", "CharEdPresetRequestRunning" );
            return;
        }
        if ( _bPresetsRead == SW_TRUE )
        {
            writeSelectionAsPreset();
            return;
        }
        // 슬롯은 목록 전체라, 읽지 않은 채 쓰면 저장돼 있던 프리셋이 모두 사라진다 — 먼저 읽고 잇는다.
        loadPresets();
        _bSaveAfterRead = _presetRequest.isActive() ? SW_TRUE : SW_FALSE;
    }

    void CharacterEditorViewModel::writeSelectionAsPreset()
    {
        StagedPresetWrite staged{
            _presetStore, StagedPresetWrite::SavedSelection{ _appearance.getSelection(), _appearance.getEditStep() }
        };
        if ( staged._store.savePreset( string_view{ _paths._presetName.c_str() }, staged._savedSelection->_selection, _database ) == false )
        {
            _status = SW_LOCKEY( "EdPlugin", "CharEdPresetNeedsName" );
            return;
        }
        submitPresetWrite( std::move( staged ) );
    }

    void CharacterEditorViewModel::submitPresetWrite( StagedPresetWrite staged )
    {
        CharacterEditorStoreSubsystem* const pStore = findLocalStore();
        if ( pStore == nullptr )
            return;
        vector<uint8> bytes;
        if ( staged._store.writeBytes( bytes ) == false )
        {
            _status = SW_LOCKEY( "EdPlugin", "CharEdPresetsNotWritable" );
            return;
        }
        _stagedPresets = std::move( staged );
        _presetRequest = pStore->getChannel().submitWrite( CharacterEditorStoreSubsystem::kPresetSlot, std::move( bytes ), LocalStoreWriteParams{},
                                                           SW_DELEGATE_METHOD( LocalStoreChannel::CompletionFunction, &CharacterEditorViewModel::onPresetsWritten, this ) );
        _status        = SW_LOCKEY( "EdPlugin", "CharEdPresetsSaving" );
    }

    void CharacterEditorViewModel::onPresetsWritten( const LocalStoreCompletion& completion )
    {
        if ( completion._result != LocalStoreResult::Ok )
        {
            // 목록과 "저장된 상태" 를 그대로 둔다 — 저장된 줄 알고 넘어가지 않게.
            _status = SW_LOCKEY( "EdPlugin", "CharEdPresetSlotWriteFailed" );
            SW_LOG_ERROR_ID( "CharacterEditorViewModel.CharacterEditorPresetSlot", "Character Editor: preset slot %# could not be written (result %#)", completion._slot.c_str(), static_cast<int32>( completion._result ) );
            return;
        }
        _presetStore = std::move( _stagedPresets._store );
        if ( _stagedPresets._savedSelection.has_value() )
            _appearance.markSaved( _stagedPresets._savedSelection->_selection, _stagedPresets._savedSelection->_editStep );
        _status.clear();
        SW_LOG_INFO_ID( "CharacterEditor.PresetsSaved", "Character Editor: presets saved to slot %# (%# presets)", completion._slot.c_str(), static_cast<uint32>( _presetStore.getPresets().size() ) );
    }

    void CharacterEditorViewModel::applyPreset( string_view name )
    {
        const expected<void> loaded = _appearance.loadFromPreset( _presetStore, name, _database );
        if ( loaded.has_value() == false )
        {
            _status = SW_LOCKEYFORMAT( "EdPlugin", "CharEdPresetOpenFailed", TextArgumentList().addText( "name", name ).addText( "reason", StringUtil::toString( loaded.error() ) ) );
            return;
        }
        _paths._presetName = name;
    }

    bool CharacterEditorViewModel::validateThumbnailTarget()
    {
        if ( _presetStore.findPresetByName( string_view( _paths._presetName.c_str() ) ) == nullptr )
        {
            _status = SW_LOCKEY( "EdPlugin", "CharEdSavePresetBeforeThumbnail" );
            return false;
        }
        if ( isPresetRequestPending() || _bPresetsRead == SW_FALSE )
        {
            _status = _bPresetsRead == SW_TRUE ? SW_LOCKEY( "EdPlugin", "CharEdPresetRequestRunning" ) : SW_LOCKEY( "EdPlugin", "CharEdPresetsNotRead" );
            return false;
        }
        return findLocalStore() != nullptr;
    }

    void CharacterEditorViewModel::attachThumbnail( string_view presetName, vector<uint8> pngBytes )
    {
        CharacterEditorStoreSubsystem* const pStore = findLocalStore();
        if ( pStore == nullptr || isPresetRequestPending() )
            return;
        _stagedThumbnail  = StagedThumbnail{ string{ presetName }, CharacterEditorStoreSubsystem::makeThumbnailSlot( _presetStore, presetName ) };
        _thumbnailRequest = pStore->getChannel().submitWrite( _stagedThumbnail._slot, std::move( pngBytes ), LocalStoreWriteParams{},
                                                              SW_DELEGATE_METHOD( LocalStoreChannel::CompletionFunction, &CharacterEditorViewModel::onThumbnailWritten, this ) );
        _status           = SW_LOCKEY( "EdPlugin", "CharEdThumbnailSaving" );
    }

    void CharacterEditorViewModel::onThumbnailWritten( const LocalStoreCompletion& completion )
    {
        StagedPresetWrite staged{ _presetStore, nullopt };
        const bool        bAttachable = completion._result == LocalStoreResult::Ok && staged._store.setThumbnailSlot( _stagedThumbnail._presetName, _stagedThumbnail._slot );
        if ( bAttachable == false )
        {
            _status = SW_LOCKEY( "EdPlugin", "CharEdThumbnailStoreFailed" );
            SW_LOG_ERROR_ID( "CharacterEditorViewModel.CharacterEditorThumbnailSlot", "Character Editor: thumbnail slot %# of preset '%#' could not be stored (result %#)", _stagedThumbnail._slot.c_str(), _stagedThumbnail._presetName.c_str(),
                             static_cast<int32>( completion._result ) );
            return;
        }
        SW_LOG_INFO_ID( "CharacterEditor.ThumbnailStored", "Character Editor: thumbnail of preset '%#' stored in slot %#", _stagedThumbnail._presetName.c_str(), _stagedThumbnail._slot.c_str() );
        submitPresetWrite( std::move( staged ) );
    }

    bool CharacterEditorViewModel::exportDataPreset()
    {
        const hashed_string    presetID( string_view( _paths._exportID.c_str() ) );
        CharacterAppearanceDef def;
        XMLDocument            doc;
        const expected<void>   made = AppearanceSelection::makePresetDef( _database, _appearance.getSelection(), presetID, def ).and_then( [&]
        {
            return CharacterAppearanceCatalog::writePresetToNode( def, doc.appendRoot( "CharacterAppearance" ) );
        } );
        if ( made.has_value() == false )
        {
            _status = SW_LOCKEYFORMAT( "EdPlugin", "CharEdDataPresetMakeFailed", TextArgumentList().addText( "reason", StringUtil::toString( made.error() ) ) );
            return false;
        }
        StringBuilder<constant::buffer::kMax256> presetFile;
        presetFile.appendFormat( "%#%#", presetID.c_str(), AppearanceDatabase::kPresetExtension );
        const string             assetID   = PathUtil::joinPath( string_view( _paths._exportFolder.c_str() ), presetFile.view() );
        const optional<DiskPath> writePath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( assetID );
        AssetWriter              writer{ AssetWriteBaseline::None }; // 내보내기는 연 문서가 아니다 — 읽기 전용만 본다
        const bool               bWritten = writePath.has_value() && writer.save( *writePath, [&doc]( const AbsolutePath& writable )
        { return DataDocumentUtil::saveCompleteToFile( doc, writable ); } ) == AssetWriteResult::Written;
        if ( bWritten == false )
        {
            _status = SW_LOCKEYFORMAT( "EdPlugin", "CharEdDataPresetWriteFailed", TextArgumentList().addText( "path", assetID ) );
            return false;
        }
        // 이 창의 데이터와 실행 중인 게임의 데이터에 올린다 — 씬의 컴포넌트는 게임 서비스(`AppearanceDatabase`)에서 프리셋을 푼다.
        // 쓰기는 디스크 경로, 읽기는 에셋 id 다(에셋 입구는 OS 경로를 받지 않는다).
        if ( _database.loadPresetFile( AssetID{ assetID } ) == false )
        {
            _status = SW_LOCKEYFORMAT( "EdPlugin", "CharEdExportedPresetErrors", TextArgumentList().addText( "issues", _database.getLoadIssues().joinMessages() ) );
            return false;
        }
        AppearanceDatabase* pGameData = GameInstanceSubsystem::findSubsystem<AppearanceDatabase>();
        if ( pGameData == nullptr )
        {
            SW_LOG_WARNING_ID( "CharacterEditorViewModel.ExportedAppearancePresetGame", "Exported appearance preset '%#' - this game has no AppearanceDatabase service, so scenes use it after the game loads it", presetID.c_str() );
        }
        else if ( pGameData->loadPresetFile( AssetID{ assetID } ) == false )
        {
            _status = SW_LOCKEYFORMAT( "EdPlugin", "CharEdGamePresetRejected", TextArgumentList().addText( "issues", pGameData->getLoadIssues().joinMessages() ) );
            return false;
        }
        _status.clear();
        SW_LOG_INFO_ID( "CharacterEditor.PresetExported", "Exported appearance preset '%#' to '%#'", presetID.c_str(), assetID.c_str() );
        return true;
    }

    AppearanceSelection CharacterEditorViewModel::makePreviewSelection() const
    {
        AppearanceSelection selection = _appearance.getSelection();
        if ( selection._basePresetID.empty() )
            selection._basePresetID = _pack._previewPresetID;
        return selection;
    }

    const CustomizationSchemaDef* CharacterEditorViewModel::findCustomizationSchema( const AppearanceSelection& selection ) const
    {
        if ( _bDatabaseLoaded == false )
            return nullptr;
        hashed_string schemaID = selection._schema;
        if ( schemaID.empty() )
        {
            const CharacterAppearanceDef* pPreset = _database.getPresets().findPreset( selection._basePresetID.empty() ? _pack._previewPresetID : selection._basePresetID );
            if ( pPreset != nullptr )
                schemaID = pPreset->_schema;
        }
        return schemaID.empty() ? nullptr : _database.getSchemas().findSchema( schemaID );
    }

    bool CharacterEditorViewModel::hasBasePresetInData() const
    {
        return _database.getPresets().findPreset( _appearance.getSelection()._basePresetID ) != nullptr;
    }

    void CharacterEditorViewModel::refreshResolvedPreview()
    {
        const bool bStale = _bPreviewValid == false || _previewRevision != _appearance.getRevision();
        if ( bStale == false )
            return;
        _preview       = ResolvedAppearance{};
        _previewReport = AppearanceSelectionReport{};
        _appearance.previewResolved( _database, _preview, _previewReport );
        _previewRevision = _appearance.getRevision();
        _bPreviewValid   = SW_TRUE;
    }

    uint32 CharacterEditorViewModel::countEquippedSlots() const
    {
        uint32 equipped = 0;
        for ( const AppearanceSlotRequest& request : _appearance.getSelection()._listSlot )
        {
            if ( request._itemID.empty() == false )
                ++equipped;
        }
        return equipped;
    }

    void CharacterEditorViewModel::setFitResult( const FitResult& result )
    {
        _fit     = CharacterEditorViewModelInternal::fromResult( result );
        _bHasFit = SW_TRUE;
    }

    const vector<hashed_string>& CharacterEditorViewModel::getOrCreateClipNames()
    {
        if ( _bClipNamesLoaded == false )
            loadClipNames();
        return _listClipName;
    }

    void CharacterEditorViewModel::loadClipNames()
    {
        _listClipName.clear();
        _bClipNamesLoaded = SW_TRUE;
        if ( _paths._animationSet.empty() )
            return;
        // 런타임과 같은 공유 캐시의 한 벌을 읽는다(사본을 읽지 않는다).
        const shared_ptr<const AnimationSet> pAnimationSet = SharedAssetCache<AnimationSet>::load( string_view( _paths._animationSet.c_str() ) ).snapshot();
        if ( pAnimationSet == nullptr )
            return;                                                            // 셋이 까닭을 남겼다
        for ( const AnimationSet::Entry& entry : pAnimationSet->getEntries() ) // 표는 이름순이다
        {
            _listClipName.push_back( hashed_string( string_view{ entry._name } ) );
        }
    }

    void CharacterEditorViewModel::reportEdit( const expected<void>& result )
    {
        _status = result.has_value() ? string{} : StringUtil::toString( result.error() );
    }
} // namespace sw::editor

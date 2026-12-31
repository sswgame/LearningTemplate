#include "pch.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogFileSession.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogValidation.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Text/Localization/LocalizedText.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 종류 이름, 같으면 에셋 id 순입니다. */
        bool isBefore( const CatalogFileList::Row& lhs, const CatalogFileList::Row& rhs )
        {
            const int32 byType = StringUtil::compare( lhs._typeLabel, rhs._typeLabel, TextCase::IgnoreCase );
            return byType != 0 ? byType < 0 : StringUtil::compare( lhs._assetID, rhs._assetID ) < 0;
        }
    } // namespace

    CatalogFileSession::CatalogFileSession( CommandStack& stack, DataInheritanceSource* pInheritanceSource, CatalogDocument::InteractionDelegate readInteraction )
        : _document{ stack, std::move( readInteraction ) }
        , _pInheritanceSource{ pInheritanceSource }
        , _listWarning{}
        , _typeLabel{}
        , _previousText{}
        , _validationState{ ValidationState::None }
    {
    }

    void CatalogFileSession::open( string typeLabel, string text )
    {
        _typeLabel = std::move( typeLabel );
        _document.setInheritanceSource( _pInheritanceSource );
        (void)_document.load( text ); // 깨진 원문도 글 상자로 고치게 연다 — 이유는 문서의 `getError` 에 있다
        _previousText = std::move( text );
        _status.clear();
        clearValidation();
    }

    expected<ReadResult, string> CatalogFileSession::readDocument( string_view path, CatalogFileText& outStaged, string& /*outStatus*/ ) const
    {
        if ( path.empty() )
            return ReadResult::Missing; // 아직 고른 파일이 없다 — 빈 문서라 저장할 것이 없다
        const string             assetID{ path };
        const optional<DiskPath> absolutePath = EditorPaths::getAssetPaths().findLooseFile( assetID ); // 붙인 도메인과 게임 폴더를 거치므로 루트에 직접 붙이지 않는다
        if ( absolutePath.has_value() == false || FileUtil::readTextFile( *absolutePath, outStaged._text ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "CatalogPanel.CouldNotReadCatalog", "Could not read catalog file '%#'", assetID.c_str() );
            return unexpected( SW_LOCKEY( "EdStatus", "CatalogReadFailed" ) );
        }
        const AssetTypeDesc* pType = AssetTypeRegistry::findSingleMatch( assetID );
        outStaged._typeLabel       = pType != nullptr ? string( pType->_name ) : string();
        SW_LOG_INFO_ID( "Catalog.Opened", "Catalog opened %#", assetID.c_str() );
        return ReadResult::Read;
    }

    void CatalogFileSession::applyDocument( string_view /*path*/, CatalogFileText&& staged, ReadResult /*result*/ ) noexcept
    {
        open( std::move( staged._typeLabel ), std::move( staged._text ) );
    }

    bool CatalogFileSession::applyText( string_view text )
    {
        _document.applyText( text );
        return true;
    }

    bool CatalogFileSession::writeDocument( AssetWriter& writer, const optional<DiskPath>& diskPath, string_view assetID )
    {
        if ( _document.isParsed() == false )
        {
            _status = SW_LOCKEY( "EdStatus", "CatalogFixXMLBeforeSave" );
            return false;
        }
        if ( diskPath.has_value() == false )
        {
            SW_LOG_ERROR_ID( "CatalogPanel.CouldNotWriteCatalog", "Could not write catalog file '%#'", assetID );
            _status = SW_LOCKEY( "EdStatus", "CatalogWriteFailed" );
            return false;
        }
        // 덮기 전 디스크의 글을 "이전 파일" 로 남긴다. 밖에서 바뀐 글을 모르고 덮어도 되쓸 수 있다. 작은 XML 한 번 읽기라 되쓰기를 안 하는 창도 같은 차례를 탄다.
        string           replacedText;
        const ReadResult replacedRead = FileUtil::readOptionalTextFile( *diskPath, replacedText );
        if ( replacedRead == ReadResult::Invalid )
        {
            // 못 읽은 글은 "이전 파일" 로 남길 수 없어 덮으면 되쓸 길이 없다. 이유는 읽기가 남겼다
            _status = SW_LOCKEY( "EdStatus", "CatalogDiskReadFailed" );
            return false;
        }
        if ( replacedRead == ReadResult::Missing )
            replacedText = _document.getSavedText(); // 지워진 파일은 다시 만든다
        const AssetWriteResult written = writer.writeText( *diskPath, _document.getText() );
        if ( written == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( written == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "CatalogPanel.CouldNotWriteCatalog", "Could not write catalog file '%#'", assetID );
            _status = SW_LOCKEY( "EdStatus", "CatalogWriteFailed" );
            return false;
        }
        SW_LOG_INFO_ID( "CatalogPanel.CatalogSaved", "Catalog saved %#", assetID );
        onSaved( std::move( replacedText ) );
        return true;
    }

    bool CatalogFileSession::saveDocument( AssetWriter& writer, const optional<DiskPath>& diskPath, string_view assetID )
    {
        if ( writeDocument( writer, diskPath, assetID ) == false )
            return false;
        validateSavedFile( assetID );
        return true;
    }

    void CatalogFileSession::onSaved( string replacedText )
    {
        _previousText = std::move( replacedText );
        _document.markSaved();
    }

    void CatalogFileSession::onRestored()
    {
        _document.replaceSavedText( _previousText ); // 되돌린 글이 디스크와 문서의 새 기준이다
    }

    void CatalogFileSession::reportEdit( bool bEdited )
    {
        if ( bEdited )
        {
            // 고친 글은 아직 검증하지 않았다 — 앞 저장의 결과를 그대로 두면 지금 글의 판정처럼 읽힌다
            clearValidation();
            _status.clear();
        }
        else if ( _document.isParsed() && _document.getError().empty() == false )
        {
            // 깨진 원문의 이유는 문서 상태라 옮기지 않는다(창이 그 자리에서 보인다)
            _status = _document.getError();
            _document.setError( string_view{} );
        }
    }

    void CatalogFileSession::clearValidation()
    {
        _listWarning.clear();
        _validationState = ValidationState::None;
    }

    void CatalogFileSession::onValidated( bool bLoaded, vector<string>&& listWarning )
    {
        _listWarning     = std::move( listWarning );
        _validationState = bLoaded && _listWarning.empty() ? ValidationState::Passed : ValidationState::Failed;
        _status          = _document.isUnsaved() ? string{ SW_LOCKEY( "EdStatus", "CatalogValidatedSavedFileOnly" ) } : string();
    }

    void CatalogFileSession::validateSavedFile( string_view assetPath )
    {
        clearValidation();
        const AssetTypeDesc* pType = _typeLabel.empty() ? nullptr : AssetTypeRegistry::findType( _typeLabel );
        if ( pType == nullptr )
        {
            _status = SW_LOCKEY( "EdStatus", "CatalogTypeNotRegistered" );
            return;
        }
        vector<string> listWarning;
        const bool     bLoaded = CatalogValidation::validate( *pType, assetPath, listWarning );
        onValidated( bLoaded, std::move( listWarning ) );
        if ( _validationState == ValidationState::Passed )
            SW_LOG_INFO_ID( "Catalog.ValidationPassed", "Catalog validation passed (%#)", _typeLabel.c_str() );
        else
            SW_LOG_INFO_ID( "CatalogPanel.CatalogValidationFailedWarnings", "Catalog validation failed (%#): %# warnings", _typeLabel.c_str(), _listWarning.size() );
    }

    CatalogFileList::CatalogFileList()
        : _listRow{}
        , _listGroup{}
        , _groupFilter{}
        , _scanJob{}
        , _groupRebuildCount{ 0 }
        , _bGroupsStale{ SW_TRUE }
        , _bReady{ SW_FALSE }
    {
    }

    void CatalogFileList::requestScan()
    {
        _bReady = SW_FALSE;
        _scanJob.start<&CatalogFileList::scan>( "Editor.Catalog.Scan", EditorAssetScanInput::capture() );
    }

    void CatalogFileList::update()
    {
        vector<Row> listRow;
        if ( _scanJob.take( listRow ) != AsyncLoadState::Ready )
            return;
        setRows( std::move( listRow ) );
        _bReady = SW_TRUE;
    }

    optional<vector<CatalogFileList::Row>> CatalogFileList::scan( const EditorAssetScanInput& input, const StopToken& stopToken )
    {
        vector<EditorAssetIndexEntry> listEntry;
        input.collectEntries( listEntry, stopToken );
        vector<Row> listRow;
        for ( const EditorAssetIndexEntry& entry : listEntry )
        {
            if ( stopToken.isStopRequested() )
                return nullopt;
            // 종류 표와 팩 선언(`IAssetTypeSource`)은 잠그고 읽어 워커에서 불러도 된다.
            const AssetTypeDesc* pType = AssetTypeRegistry::findSingleMatch( entry._path );
            if ( pType == nullptr )
                continue; // 카탈로그가 아니거나(0) 종류가 겹치는(스키마 테스트가 잡는다) 파일은 이 창이 다루지 않는다
            listRow.push_back( Row{ entry._path, string{ pType->_name } } );
        }
        return listRow;
    }

    void CatalogFileList::setRows( vector<Row>&& listRow )
    {
        _listRow = std::move( listRow );
        VectorUtil::sort( _listRow, &isBefore );
        _bGroupsStale = SW_TRUE;
    }

    const vector<CatalogFileList::Group>& CatalogFileList::updateGroups( string_view filter )
    {
        if ( _bGroupsStale == SW_FALSE && string_view{ _groupFilter } == filter )
            return _listGroup;
        _bGroupsStale = SW_FALSE;
        _groupFilter  = string{ filter };
        ++_groupRebuildCount;
        _listGroup.clear();
        const EditorListFilter listFilter{ filter };
        for ( uint32 rowIndex = 0; rowIndex < static_cast<uint32>( _listRow.size() ); ++rowIndex )
        {
            const Row& row = _listRow[rowIndex];
            if ( listFilter.matchesAny( { string_view( row._assetID ), string_view( row._typeLabel ) } ) == false )
                continue;
            if ( _listGroup.empty() || _listGroup.back()._typeLabel != row._typeLabel )
            {
                _listGroup.emplace_back();
                _listGroup.back()._typeLabel = row._typeLabel;
            }
            _listGroup.back()._listRow.push_back( rowIndex );
        }
        return _listGroup;
    }
} // namespace sw::editor

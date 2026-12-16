// 문서 패널 자동 저장 사본의 디스크 규칙과 쓰기 잡입니다.
#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorDocumentAutosaveWriteJob.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Commands/Scene/EditorAutosaveCommands.h"

#include "Engine/Content/AssetIndex.h"

namespace sw::editor
{
    namespace
    {
        struct EditorDocumentAutosaveInternal
        {
            static constexpr const utf8* kTextSuffix = ".autosave.txt";
            static constexpr const utf8* kMetaSuffix = ".meta";

            static AbsolutePath makeFolder( const AbsolutePath& sessionFolder ) { return sessionFolder.join( EditorDocumentAutosaveEntry::kFolderName ); }
            static AbsolutePath makePath( const AbsolutePath& sessionFolder, string_view documentPath, string_view suffix )
            {
                StringBuilder<constant::buffer::kMax256> fileNameBuilder;
                fileNameBuilder.appendFormat( "%#%#", EditorAutosaveCommands::makeSlotName( documentPath ), suffix );
                return makeFolder( sessionFolder ).join( fileNameBuilder.view() );
            }
        };
    } // namespace

    bool EditorDocumentAutosaveEntry::write( const AbsolutePath& sessionFolder ) const
    {
        using Internal = EditorDocumentAutosaveInternal;
        if ( _documentPath.empty() )
            return false;
        const AbsolutePath textPath = Internal::makePath( sessionFolder, _documentPath, Internal::kTextSuffix );
        if ( FileUtil::writeFile( textPath, _text ).has_value() == false )
            return false;
        StringBuilder<constant::buffer::kMax512> metaBuilder;
        metaBuilder.appendFormat( "document=%#\npanel=%#\nproject=%#\nsourceHash=%#\nsaved=%#\n", AssetIndex::makeIndexedReferenceText( _documentPath ), _panelID, _projectRoot, _sourceContentHash,
                                  FileUtil::getCurrentFileWriteTime() );
        if ( FileUtil::writeFile( Internal::makePath( sessionFolder, _documentPath, Internal::kMetaSuffix ), metaBuilder.view() ).has_value() == false )
        {
            (void)FileUtil::tryRemoveFile( textPath ); // 메타 없는 사본은 어디 것인지 모른다
            return false;
        }
        return true;
    }

    void EditorDocumentAutosaveEntry::remove( const AbsolutePath& sessionFolder, string_view documentPath )
    {
        using Internal = EditorDocumentAutosaveInternal;
        if ( sessionFolder.empty() || documentPath.empty() )
            return;
        for ( const utf8* pSuffix : { Internal::kTextSuffix, Internal::kMetaSuffix } )
        {
            const AbsolutePath path = Internal::makePath( sessionFolder, documentPath, pSuffix );
            if ( FileUtil::exists( path ) )
                (void)FileUtil::tryRemoveFile( path );
        }
    }

    void EditorDocumentAutosaveEntry::scan( const vector<AbsolutePath>& listSessionFolder, string_view projectRoot, expected<uint64> ( *computeSourceHash )( const EditorDocumentAutosaveEntry& entry ),
                                            vector<EditorDocumentAutosaveEntry>& outListEntry )
    {
        using Internal = EditorDocumentAutosaveInternal;
        outListEntry.clear();
        const ComparableDiskPath projectKey = PathText::makeComparableDiskPath( projectRoot ); // 사본마다 견주는 고정 쪽은 한 번 접는다
        for ( const AbsolutePath& sessionFolder : listSessionFolder )
        {
            vector<AbsolutePath> listFile;
            if ( FileUtil::collectFiles( Internal::makeFolder( sessionFolder ), "", listFile, ScanDepth::TopOnly ) == false )
                continue; // 문서 사본이 없는 세션이다
            for ( const AbsolutePath& file : listFile )
            {
                if ( StringUtil::endsWith( file.str(), Internal::kMetaSuffix ) == false )
                    continue;
                string metaText;
                if ( FileUtil::readTextFile( file, metaText ).has_value() == false )
                    continue;
                EditorDocumentAutosaveEntry entry{};
                entry._documentReference                      = EditorAutosaveCommands::findMetaValue( metaText, "document" );
                const expected<AssetReferenceTarget> document = AssetIndex::readReferenceText( entry._documentReference );
                entry._documentPath                           = document.has_value() ? document->_path : entry._documentReference;
                entry._panelID                                = EditorAutosaveCommands::findMetaValue( metaText, "panel" );
                entry._projectRoot                            = EditorAutosaveCommands::findMetaValue( metaText, "project" );
                (void)StringUtil::parseUint64( EditorAutosaveCommands::findMetaValue( metaText, "sourceHash" ), entry._sourceContentHash ); // 없으면 0 — 새 문서로 본다
                (void)StringUtil::parseInt64( EditorAutosaveCommands::findMetaValue( metaText, "saved" ), entry._savedTicks );              // 없으면 0 — 창이 "-" 로 보인다
                entry._textAbs = file.removeExtension().appendSuffix( Internal::kTextSuffix );
                if ( entry._documentPath.empty() || FileUtil::exists( entry._textAbs ) == false )
                    continue; // 짝이 없는 메타 — 복구할 글이 없다
                // 다른 프로젝트 · 바뀐 원본에는 적용하지 않는다(씬 자동 저장과 같은 규칙) — 사본이 남의 일을 덮지 않게.
                // 읽지 못한 원본은 기준과 견줄 수 없다 — 0(새 문서)으로 보면 기록이 0 인 사본이 그 원본을 덮는다.
                if ( PathText::isSameDiskPath( projectKey, entry._projectRoot ) == false )
                {
                    entry._refusal = "it was written for another project";
                }
                else if ( document.has_value() == false )
                {
                    entry._refusal = "the original document is gone";
                }
                else
                {
                    const expected<uint64> currentHash = computeSourceHash( entry );
                    if ( currentHash.has_value() == false )
                        entry._refusal = "the original document could not be read";
                    else if ( *currentHash != entry._sourceContentHash )
                        entry._refusal = "the original document changed after this copy";
                }
                outListEntry.push_back( std::move( entry ) );
            }
        }
    }

    bool EditorDocumentAutosaveEntry::isCopyOf( string_view documentPath ) const
    {
        // `makePath( 세션 폴더, … )` 와 견주는 것과 같다 — 세션 폴더는 이 사본의 할아버지라 사본 폴더 이름과 파일 이름만 뷰로 견준다(항목마다 경로 셋을 짓지 않는다).
        StringBuilder<constant::buffer::kMax256> fileNameBuilder;
        fileNameBuilder.appendFormat( "%#%#", EditorAutosaveCommands::makeSlotName( documentPath ), EditorDocumentAutosaveInternal::kTextSuffix );
        const string_view folderName = PathText::getFileNamePart( PathText::getFolderPart( _textAbs.str() ) );
        return folderName == string_view( EditorDocumentAutosaveEntry::kFolderName ) && PathText::getFileNamePart( _textAbs.str() ) == fileNameBuilder.view();
    }

    string EditorDocumentAutosaveEntry::makeFileID( string_view absolutePath )
    {
        string relative;
        return PathText::tryMakePathUnderRoot( ProcessRoots::get()._project.str(), absolutePath, relative ) ? relative : PathText::normalizeSeparators( absolutePath );
    }

    optional<AbsolutePath> EditorDocumentAutosaveEntry::resolveFileID( string_view fileID )
    {
        return AbsolutePath::tryResolve( fileID, ProcessRoots::get()._project );
    }

    bool EditorDocumentAutosaveEntry::readText( string& outText ) const
    {
        return FileUtil::readTextFile( _textAbs, outText ).has_value();
    }

    void EditorDocumentAutosaveWriteJob::request( EditorDocumentAutosaveBatch batch )
    {
        const uint32 generation = beginRequest( std::move( batch ) );
        submitJob( "EditorDocumentAutosaveWrite", SW_DELEGATE_FUNCTION( TaskArgsDelegate, EditorDocumentAutosaveWriteJob::runJob ), MakeTaskArgs( _pState, generation ) );
    }

    void EditorDocumentAutosaveWriteJob::runJob( const TaskArgs& args )
    {
        const shared_ptr<State>     pState     = args.get<shared_ptr<State>>( 0 );
        const uint32                generation = args.get<uint32>( 1 );
        EditorDocumentAutosaveBatch batch;
        if ( readInput( pState, generation, batch ) == false )
            return;
        vector<EditorDocumentAutosaveEntry> listWritten;
        for ( EditorDocumentAutosaveEntry& entry : batch._listEntry )
        {
            if ( entry.write( batch._sessionFolder ) == false )
            {
                SW_LOG_WARNING_ID( "EditorDocumentAutosave.CopyFailed", "Autosave: could not write a copy of document '%#'", entry._documentPath );
                continue;
            }
            entry._text.clear(); // 게임 스레드는 id · 해시 · 낸 패널만 읽는다
            listWritten.push_back( std::move( entry ) );
        }
        publish( pState, generation, std::move( listWritten ) );
    }
} // namespace sw::editor

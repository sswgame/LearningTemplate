#include "pch.h"

#include "Editor/Base/Asset/AssetWriter.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/EditorAssetWriteKey.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

namespace sw::editor
{
    /** @brief 기준과 다른 디스크 내용입니다(`findDiskChange`). */
    struct AssetWriter::DiskChange
    {
        size_t           _entryIndex{ 0 }; ///< `_listEntry` 의 그 항목
        expected<uint64> _hash;            ///< 디스크 내용의 해시. 읽지 못하면 오류(바뀐 것으로 본다)
    };

    namespace
    {
        struct AssetWriterInternal
        {
            /** @brief 거절을 알림 창에 띄웁니다. 셸 없는 호스트(테스트 · 명령줄 도구)에는 알림 창이 없다 — 로그만 남는다. */
            static void notifyRefused( const utf8* pTitle, string_view message )
            {
                EditorNotificationSubsystem* const pNotification = editor::EditorSubsystem::findSubsystem<EditorNotificationSubsystem>();
                if ( pNotification != nullptr )
                    pNotification->push( { pTitle, message, NotificationType::Warning } );
            }

            /** @brief @p path 의 지금 디스크 내용 해시입니다. 없거나 읽지 못하면 0(기준 없음)입니다. */
            static uint64 computeBaselineHash( const DiskPath& path )
            {
                if ( FileUtil::isRegularFile( path ) == false )
                    return 0;
                const expected<uint64> hash = ContentHash::computeFile( path );
                return hash.has_value() ? *hash : 0;
            }

            /**
             * @brief 저장할 기본 파일 @p path 를 지금 플랫폼의 전용 파일이 덮고 있으면 알림 · 경고 로그를 남기고 true 입니다.
             * @details 편집기가 연 내용은 전용 파일의 것이고 저장할 자리(`AssetPaths::toDiskPath`)는 기본 파일이다. 그대로 쓰면 다른 플랫폼이 읽는 기본 파일이 전용 내용으로 바뀐다.
             */
            [[nodiscard]] static bool warnIfHiddenByPlatformFile( const DiskPath& path )
            {
                const AssetPaths* const pAssetPaths = editor::EditorSubsystem::findSubsystem<AssetPaths>();
                const string            assetID     = pAssetPaths != nullptr ? AssetPaths::toContentAssetID( pAssetPaths->getRootFolderPath(), path.str() ) : string{};
                if ( assetID.empty() )
                    return false; // 콘텐츠 트리 밖이거나 전용 파일 자신이다
                const AbsolutePath readPath = AssetPaths::findPlatformContentPath( pAssetPaths->getRootFolderPath(), pAssetPaths->getTargetPlatform(), assetID );
                if ( readPath.isSamePath( path ) )
                    return false;
                SW_LOG_WARNING_ID( "AssetWriter.HiddenByPlatformFile", "저장하지 않았습니다. 이 빌드는 '%#' 대신 플랫폼 전용 파일 '%#' 을 읽습니다", path.str(), readPath.str() );
                notifyRefused( SW_LOCKEY( "EdCommon", "SaveRefusedTitle" ),
                               SW_LOCKEYFORMAT( "EdCommon", "SaveHiddenByPlatformFile", TextArgumentList().addText( "path", path.str() ).addText( "platformPath", readPath.str() ) ) );
                return true;
            }
        };
    } // namespace

    AssetReadBaseline::AssetReadBaseline( const DiskPath& path )
        : AssetReadBaseline{ path, AssetWriterInternal::computeBaselineHash( path ) }
    {
    }

    AssetReadBaseline::AssetReadBaseline( DiskPath path, const uint64 storedHash )
        : _path{ std::move( path ) }
        , _hash{ storedHash }
    {
    }

    AssetWriter::AssetWriter( AssetWriteBaseline /*baseline*/ )
        : _listEntry{}
    {
    }

    optional<string> AssetWriter::findReadOnlyAtOrUnder( const DiskPath& path )
    {
        if ( path.empty() )
            return nullopt;
        if ( FileUtil::isFolder( path ) == false )
            return FileUtil::isReadOnlyFile( path ) ? optional<string>{ path.str() } : nullopt; // 없는 파일(새로 만들 자리)은 막지 않는다
        vector<DiskPath> listFile;
        if ( FileUtil::collectFiles( path, "", listFile, ScanDepth::Recursive ) == false )
            return nullopt; // 목록을 못 읽은 폴더는 옮기기 · 지우기 자체가 이유를 남기고 진다
        for ( const DiskPath& filePath : listFile )
        {
            if ( FileUtil::isReadOnlyFile( filePath ) )
                return PathUtil::normalizeSeparators( filePath.str() );
        }
        return nullopt;
    }

    bool AssetWriter::warnIfReadOnly( const DiskPath& path, const utf8* pRefusedTitleKey )
    {
        const optional<string> readOnlyPath = findReadOnlyAtOrUnder( path );
        if ( readOnlyPath.has_value() == false )
            return false;
        SW_LOG_WARNING_ID( "AssetWriter.ReadOnly", "Not changed - '%#' is read-only (not checked out), lock it first", *readOnlyPath );
        AssetWriterInternal::notifyRefused( LocalizedText::find( pRefusedTitleKey, pRefusedTitleKey ), SW_LOCKEYFORMAT( "EdCommon", "ContentReadOnly", TextArgumentList().addText( "path", *readOnlyPath ) ) );
        return true;
    }

    bool AssetWriter::validateCreate( const DiskPath& path )
    {
        if ( FileUtil::isRegularFile( path ) == false )
            return true;
        SW_LOG_WARNING_ID( "AssetWriter.TargetExists", "Not saved - '%#' already exists and is not the open document, open it to edit it or save to a new path", path.str() );
        AssetWriterInternal::notifyRefused( SW_LOCKEY( "EdCommon", "SaveRefusedTitle" ),
                                            SW_LOCKEYFORMAT( "EdCommon", "SaveAsTargetExists", TextArgumentList().addText( "path", path.str() ) ) );
        return false;
    }

    const AssetWriter::Entry* AssetWriter::find( string_view path ) const
    {
        const ComparableDiskPath key = PathUtil::makeComparableDiskPath( path );
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._key == key.view() )
                return &entry;
        }
        return nullptr;
    }

    AssetWriter::Entry* AssetWriter::find( string_view path )
    {
        return const_cast<Entry*>( std::as_const( *this ).find( path ) );
    }

    void AssetWriter::setBaseline( const DiskPath& path, const uint64 hash )
    {
        Entry* pEntry = find( path.str() );
        if ( hash == 0 )
        {
            VectorUtil::removeIf( _listEntry, [pEntry]( const Entry& entry )
            { return &entry == pEntry; } );
            return;
        }
        if ( pEntry == nullptr )
        {
            _listEntry.push_back( Entry{ PathUtil::makeComparableDiskPath( path.str() ).str(), 0, 0 } );
            pEntry = &_listEntry.back();
        }
        pEntry->_hash        = hash;
        pEntry->_refusedHash = 0;
    }

    void AssetWriter::acceptRead( const AssetReadBaseline& baseline )
    {
        setBaseline( baseline.getPath(), baseline.getHash() );
    }

    void AssetWriter::captureWritten( const DiskPath& path )
    {
        setBaseline( path, AssetWriterInternal::computeBaselineHash( path ) );
    }

    uint64 AssetWriter::getBaselineHash( const DiskPath& path ) const
    {
        const Entry* const pEntry = find( path.str() );
        return pEntry != nullptr ? pEntry->_hash : 0;
    }

    void AssetWriter::captureLoaded( const DiskPath& path, const uint64 contentHash )
    {
        const Entry* const pEntry = find( path.str() );
        if ( pEntry == nullptr || pEntry->_hash != contentHash )
            setBaseline( path, contentHash );
    }

    bool AssetWriter::readText( const DiskPath& path, string& outText )
    {
        const AssetReadBaseline baseline{ path };
        if ( FileUtil::readTextFile( path, outText ).has_value() == false )
            return false;
        acceptRead( baseline );
        return true;
    }

    optional<AssetWriter::DiskChange> AssetWriter::findDiskChange( const DiskPath& path ) const
    {
        const Entry* const pEntry = find( path.str() );
        if ( pEntry == nullptr || FileUtil::isRegularFile( path ) == false )
            return nullopt; // 기준이 없거나(새 자리) 지워졌다(다시 만든다)
        expected<uint64> hash = ContentHash::computeFile( path );
        if ( hash.has_value() && *hash == pEntry->_hash )
            return nullopt;
        return DiskChange{ static_cast<size_t>( pEntry - _listEntry.data() ), hash }; // 읽지 못하면 바뀐 것으로 본다 — 모르는 내용을 말없이 덮지 않는다
    }

    bool AssetWriter::isChangedOnDisk( const DiskPath& path ) const
    {
        return findDiskChange( path ).has_value();
    }

    AssetWriteResult AssetWriter::replaceText( const DiskPath& path, const FileExpectation& expected, string_view text )
    {
        const bool bExists = FileUtil::isRegularFile( path );
        if ( bExists != expected.isFileRequired() )
        {
            SW_LOG_WARNING_ID( "AssetWriter.UndoTargetMismatch", "Undo/redo did not write '%#' - the file %# (moved, deleted or created since)", path.str(),
                               bExists ? "exists where none was" : "is gone" );
            return AssetWriteResult::Refused;
        }
        AssetWriter writer{ AssetWriteBaseline::Captured };
        if ( bExists )
        {
            // 기대 글은 대개 `readTextFile` 이 BOM 을 뗀 글이다. 글이 같으면 디스크의 바이트를 기준으로 둔다 — BOM 만 다른 파일을 밖에서 바뀐 것으로 보지 않는다.
            const string_view expectedText = expected.getText();
            const string_view expectedBody = StringUtil::skipUTF8Bom( expectedText );
            vector<uint8>     diskBytes;
            const bool        bRead     = FileUtil::readFile( path, diskBytes ).has_value();
            const string_view diskText  = StringUtil::viewBytes( diskBytes );
            const bool        bSameText = bRead && StringUtil::skipUTF8Bom( diskText ) == expectedBody;
            writer.setBaseline( path, bSameText ? ContentHash::computeBytesHash( diskBytes ) : ContentHash::computeBytesHash( { reinterpret_cast<const uint8*>( expectedText.data() ), expectedText.size() } ) );
        }
        return writer.writeText( path, text );
    }

    bool AssetWriter::validateUnchanged( const DiskPath& path )
    {
        // 바뀜 판정이 낸 해시를 그대로 쓴다. 거절한 내용을 다시 저장할 때 찾기 · 파일 해시를 두 번 하지 않는다.
        const optional<DiskChange> change = findDiskChange( path );
        if ( change.has_value() == false )
            return true;
        Entry&                  entry = _listEntry[change->_entryIndex];
        const expected<uint64>& hash  = change->_hash;
        if ( hash.has_value() && *hash == entry._refusedHash )
            return true; // 이미 알린 내용이다 — 알고 다시 저장한다. 읽지 못한 파일은 알린 내용과 같다고 볼 수 없어 매번 막는다
        entry._refusedHash = hash.has_value() ? *hash : 0;
        SW_LOG_WARNING_ID( "AssetWriter.ChangedOnDisk", "Not saved - '%#' changed on disk after it was opened, save again to overwrite it", path.str() );
        AssetWriterInternal::notifyRefused( SW_LOCKEY( "EdCommon", "SaveRefusedTitle" ),
                                            SW_LOCKEYFORMAT( "EdCommon", "ContentChangedOnDisk", TextArgumentList().addText( "path", path.str() ) ) );
        return false;
    }

    bool AssetWriter::validateSave( span<const DiskPath> listPath )
    {
        for ( const DiskPath& path : listPath )
        {
            if ( AssetWriterInternal::warnIfHiddenByPlatformFile( path ) || warnIfReadOnly( path, SW_LOCKEYREF( "EdCommon", "SaveRefusedTitle" ) ) )
                return false;
        }
        bool bAllowed = true;
        for ( const DiskPath& path : listPath )
        {
            if ( validateUnchanged( path ) == false )
                bAllowed = false; // 바뀐 파일을 모두 한 번에 알린다 — 하나씩 알리면 저장을 파일 수만큼 다시 해야 한다
        }
        return bAllowed;
    }

    AssetWriteResult AssetWriter::beginWrite( const DiskPath& path, AbsolutePath& outWritable )
    {
        if ( validateSave( span<const DiskPath>( &path, 1 ) ) == false )
            return AssetWriteResult::Refused;
        outWritable = EditorAssetWriteKey::toWritablePath( path );
        return FileUtil::ensureParentFolderExists( outWritable ).has_value() ? AssetWriteResult::Written : AssetWriteResult::Failed;
    }

    // 글 · 바이트를 쓰는 둘은 기준을 쓴 바이트의 해시로 적는다. 디스크 내용과 같은 값이고(`ContentHash::computeFile` 은 같은 FNV 걸음),
    // 자기 쓰기는 해시 캐시에 남지 않아(`recordOwnWrite`) `captureWritten` 이 방금 쓴 파일 전체를 다시 읽던 자리다.
    AssetWriteResult AssetWriter::writeText( const DiskPath& path, string_view text )
    {
        const auto writeTo = [text]( const AbsolutePath& writable )
        { return FileUtil::writeFile( writable, text ).has_value(); };
        const AssetWriteResult written = writeThrough( path, writeTo );
        if ( written == AssetWriteResult::Written )
            setBaseline( path, ContentHash::computeBytesHash( { reinterpret_cast<const uint8*>( text.data() ), text.size() } ) );
        return written;
    }

    AssetWriteResult AssetWriter::writeBytes( const DiskPath& path, span<const uint8> bytes )
    {
        const auto writeTo = [bytes]( const AbsolutePath& writable )
        { return FileUtil::writeFile( writable, bytes ).has_value(); };
        const AssetWriteResult written = writeThrough( path, writeTo );
        if ( written == AssetWriteResult::Written )
            setBaseline( path, ContentHash::computeBytesHash( bytes ) );
        return written;
    }
} // namespace sw::editor

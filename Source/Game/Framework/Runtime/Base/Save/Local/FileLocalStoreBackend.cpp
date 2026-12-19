#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackend.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"

#include "Game/Framework/Runtime/Base/Save/Local/LocalSealContext.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct FileLocalStoreBackendInternal
        {
            /** @brief 봉투 파일 @p path 를 읽습니다. 어떤 봉투보다 큰 파일은 읽지 않고 Corrupt 입니다(밖에서 바꾼 파일 하나가 메모리를 다 쓰지 않게). */
            static LocalStoreResult readEnvelope( const AbsolutePath& path, vector<uint8>& outEnvelopeBytes )
            {
                if ( FileUtil::isRegularFile( path ) == false )
                    return LocalStoreResult::NotFound;
                FileStat stat{};
                if ( FileUtil::getFileStat( path, stat ) && stat._sizeBytes > LocalSealContext::kMaxEnvelopeSize )
                    return LocalStoreResult::Corrupt;
                return FileUtil::readFile( path, outEnvelopeBytes ).has_value() ? LocalStoreResult::Ok : LocalStoreResult::IOError;
            }
        };
    } // namespace

    FileLocalStoreBackend::FileLocalStoreBackend( const AbsolutePath& rootFolder )
        : _rootFolder{ rootFolder.join( {} ) }
    {
        (void)FileUtil::ensureFolderExists( _rootFolder ); // 못 만들면 ensure 가 폴더와 이유를 남기고 뒤따르는 쓰기가 실패로 답한다
    }

    LocalStoreResult FileLocalStoreBackend::readSlot( const string& slot, vector<uint8>& outEnvelopeBytes )
    {
        return FileLocalStoreBackendInternal::readEnvelope( makeSlotPath( slot ), outEnvelopeBytes );
    }

    LocalStoreResult FileLocalStoreBackend::writeSlot( const string& slot, const vector<uint8>& envelopeBytes )
    {
        const AbsolutePath path = makeSlotPath( slot );
        // 지금 파일을 한 세대 남긴다(언리얼 SaveGame 백업 슬롯 자리). 못 남기면 쓰지 않는다 — 다음 쓰기가 덮어 둘 다 잃는 일을 막는다.
        if ( FileUtil::isRegularFile( path ) && FileUtil::copyFile( path, path.appendSuffix( kPreviousGenerationSuffix ) ).has_value() == false )
            return LocalStoreResult::IOError;
        return FileUtil::writeFile( path, envelopeBytes.data(), envelopeBytes.size(), FileWriteParams{ FileSyncMode::Durable } ).has_value() ? LocalStoreResult::Ok : LocalStoreResult::IOError;
    }

    LocalStoreResult FileLocalStoreBackend::readPreviousSlot( const string& slot, vector<uint8>& outEnvelopeBytes )
    {
        return FileLocalStoreBackendInternal::readEnvelope( makeSlotPath( slot ).appendSuffix( kPreviousGenerationSuffix ), outEnvelopeBytes );
    }

    LocalStoreResult FileLocalStoreBackend::eraseSlot( const string& slot )
    {
        const AbsolutePath path = makeSlotPath( slot );
        if ( FileUtil::isRegularFile( path ) == false )
            return LocalStoreResult::NotFound;
        // 직전 세대도 지운다 — 남기면 지운 슬롯이 다음 쓰기의 깨진 읽기에서 되살아난다
        const AbsolutePath previousPath = path.appendSuffix( kPreviousGenerationSuffix );
        if ( FileUtil::isRegularFile( previousPath ) && FileUtil::removeFile( previousPath ).has_value() == false )
            return LocalStoreResult::IOError;
        return FileUtil::removeFile( path ).has_value() ? LocalStoreResult::Ok : LocalStoreResult::IOError;
    }

    LocalStoreResult FileLocalStoreBackend::listSlots( const string& groupPrefix, vector<LocalSlotEntry>& outListSlotInfo )
    {
        const size_t            firstIndex   = outListSlotInfo.size();
        const size_t            rootSize     = _rootFolder.str().size() + 1;
        const string            extension    = kSlotExtension;
        vector<LocalSlotEntry>& listSlotInfo = outListSlotInfo;
        const bool              bListed      = FileUtil::forEachFolderEntry( _rootFolder, ScanDepth::Recursive, [&]( const FolderEntry& entry )
                          {
            const bool bSlotFile = entry._bFolder == false && entry._path.size() > rootSize + extension.size() &&
                                   entry._path.substr( entry._path.size() - extension.size() ) == extension;
            if ( bSlotFile == false )
                return true;
            const string_view slot = entry._path.substr( rootSize, entry._path.size() - rootSize - extension.size() );
            if ( slot.substr( 0, groupPrefix.size() ) != groupPrefix || ILocalStore::isValidSlotName( slot ) == false )
                return true;
            LocalSlotEntry& slotInfo = listSlotInfo.emplace_back();
            slotInfo._slot           = string( slot );
            FileStat slotStat{};
            if ( FileUtil::getFileStat( entry.makePath(), slotStat ) )
            {
                slotInfo._byteCount = static_cast<int64>( slotStat._sizeBytes );
                slotInfo._writtenAt = FileUtil::toFileTimeMilliseconds( static_cast<int64>( slotStat._writeTime ) );
            }
            return true;
        } );
        if ( bListed == false )
            return LocalStoreResult::IOError;
        VectorUtil::sortRange( outListSlotInfo.begin() + static_cast<ptrdiff_t>( firstIndex ), outListSlotInfo.end(), Ascending<&LocalSlotEntry::_slot>{} );
        return LocalStoreResult::Ok;
    }

    AbsolutePath FileLocalStoreBackend::makeSlotPath( const string& slot ) const
    {
        StringBuilder<constant::buffer::kMax256> slotFile;
        slotFile.appendFormat( "%#%#", slot, kSlotExtension );
        return _rootFolder.join( slotFile.view() );
    }
} // namespace sw

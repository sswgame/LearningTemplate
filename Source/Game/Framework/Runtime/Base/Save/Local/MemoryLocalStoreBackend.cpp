#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    MemoryLocalStoreBackend::MemoryLocalStoreBackend()
        : _mutex{}
        , _slotMap{}
        , _bFailNextWrite{ SW_FALSE }
    {
    }

    LocalStoreResult MemoryLocalStoreBackend::readPreviousSlot( const string& /*slot*/, vector<uint8>& /*outEnvelopeBytes*/ )
    {
        return LocalStoreResult::NotFound;
    }

    LocalStoreResult MemoryLocalStoreBackend::readSlot( const string& slot, vector<uint8>& outEnvelopeBytes )
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        slotIt = _slotMap.find( slot );
        if ( slotIt == _slotMap.end() )
            return LocalStoreResult::NotFound;
        outEnvelopeBytes = slotIt->second._envelope;
        return LocalStoreResult::Ok;
    }

    LocalStoreResult MemoryLocalStoreBackend::writeSlot( const string& slot, const vector<uint8>& envelopeBytes )
    {
        ScopedLock<mutex> lock{ _mutex };
        if ( _bFailNextWrite == SW_TRUE )
        {
            _bFailNextWrite = SW_FALSE;
            return LocalStoreResult::IOError;
        }
        SlotEntry& entry = _slotMap[slot];
        entry._envelope  = envelopeBytes;
        entry._writtenAt = FileUtil::toFileTimeMilliseconds( FileUtil::getCurrentFileWriteTime() );
        return LocalStoreResult::Ok;
    }

    LocalStoreResult MemoryLocalStoreBackend::eraseSlot( const string& slot )
    {
        ScopedLock<mutex> lock{ _mutex };
        return _slotMap.erase( slot ) > 0 ? LocalStoreResult::Ok : LocalStoreResult::NotFound;
    }

    LocalStoreResult MemoryLocalStoreBackend::listSlots( const string& groupPrefix, vector<LocalSlotEntry>& outSlotInfos )
    {
        ScopedLock<mutex> lock{ _mutex };
        for ( const auto& [slot, entry] : _slotMap )
        {
            if ( StringUtil::startsWith( slot, groupPrefix ) == false )
                continue;
            LocalSlotEntry& slotInfo = outSlotInfos.emplace_back();
            slotInfo._slot           = slot;
            slotInfo._byteCount      = static_cast<int64>( entry._envelope.size() );
            slotInfo._writtenAt      = entry._writtenAt;
        }
        return LocalStoreResult::Ok;
    }

    void MemoryLocalStoreBackend::failNextWrite()
    {
        ScopedLock<mutex> lock{ _mutex };
        _bFailNextWrite = SW_TRUE;
    }
} // namespace sw

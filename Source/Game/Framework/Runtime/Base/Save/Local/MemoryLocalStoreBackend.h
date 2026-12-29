/**
 * @file MemoryLocalStoreBackend.h
 * @brief 메모리 로컬 저장 백엔드입니다(테스트용). 슬롯별 봉투 바이트를 들고 "쓰기 도중 꺼짐" 을 주입합니다. 앞면은 운영에서 `ThreadedLocalStore`, 테스트에서 `test::ImmediateLocalStore` 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Base/Save/Local/ILocalStoreBackend.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MemoryLocalStoreBackend
     * @brief 슬롯별 봉투 바이트입니다. 잠금 하나로 직렬화합니다(프런트 여럿이 같이 쓴다).
     */
    REFLECT( DevReflect )
    class SW_GAME_API MemoryLocalStoreBackend final : public ILocalStoreBackend
    {
    public:
        REFLECT_BODY( DevReflect );
        MemoryLocalStoreBackend();

        LocalStoreResult readSlot( const string& slot, vector<uint8>& outEnvelopeBytes ) override;
        /** @brief 직전 세대를 두지 않는다 — 메모리 쓰기는 잠금 안의 바꿔 넣기라 반쪽이 없다. 늘 NotFound 다. */
        LocalStoreResult readPreviousSlot( const string& slot, vector<uint8>& outEnvelopeBytes ) override;
        LocalStoreResult writeSlot( const string& slot, const vector<uint8>& envelopeBytes ) override;
        LocalStoreResult eraseSlot( const string& slot ) override;
        LocalStoreResult listSlots( const string& groupPrefix, vector<LocalSlotEntry>& outListSlotInfo ) override;

    private:
        struct SlotEntry
        {
            vector<uint8>        _envelope{};
            FileTimeMilliseconds _writtenAt{};
        };

        PROPERTY( NoSave )
        mutable mutex                   _mutex;
        map<string, SlotEntry> _mapSlot SW_GUARDED_BY( _mutex );
        PROPERTY( NoSave )
        uint8 _bFailNextWrite SW_GUARDED_BY( _mutex );
    };
} // namespace sw

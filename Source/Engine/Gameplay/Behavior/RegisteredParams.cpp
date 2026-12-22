#include "pch.h"

#include "Engine/Gameplay/Behavior/RegisteredParams.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    RegisteredParams::RegisteredParams( shared_ptr<const void> pParams, const void* pEntry, const LockedRegistrationListBase& entries, uint32 generation )
        : _pParams{ std::move( pParams ) }
        , _pEntry{ pEntry }
        , _pEntries{ &entries }
        , _generation{ generation }
    {
    }

    RegisteredParams& RegisteredParams::operator=( const RegisteredParams& other )
    {
        if ( this == &other )
            return *this;
        release();
        _pParams    = other._pParams; // 놓은 뒤라 비어 있다. 대입이 앞 값을 놓지 않는다
        _pEntry     = other._pEntry;
        _pEntries   = other._pEntries;
        _generation = other._generation;
        return *this;
    }

    RegisteredParams& RegisteredParams::operator=( RegisteredParams&& other ) noexcept
    {
        if ( this == &other )
            return *this;
        release();
        _pParams    = std::move( other._pParams );
        _pEntry     = other._pEntry;
        _pEntries   = other._pEntries;
        _generation = other._generation;
        return *this;
    }

    RegisteredParams::~RegisteredParams()
    {
        release();
    }

    bool RegisteredParams::isEntryRegistered() const
    {
        if ( _pParams == nullptr || _pEntries == nullptr )
            return true;
        const uint32 generation = _pEntries->getRemovalGeneration(); // 찾기 전에 읽는다
        if ( _generation.load( std::memory_order_relaxed ) == generation )
            return true;
        if ( _pEntries->containsAddress( _pEntry ) == false )
            return false;
        _generation.store( generation, std::memory_order_relaxed );
        return true;
    }

    void RegisteredParams::release()
    {
        if ( _pParams == nullptr )
            return;
        if ( isEntryRegistered() )
        {
            _pParams.reset();
            return;
        }
        // 줄이 빠졌으면 값의 해제 코드(제어 블록)가 내린 이미지에 있다. 힙 칸으로 옮겨(포인터만 바꾼다) 놓지 않고 남긴다(일부러 남기는 누수).
        (void)make_unique<shared_ptr<const void>>( std::move( _pParams ) ).release();
    }
} // namespace sw

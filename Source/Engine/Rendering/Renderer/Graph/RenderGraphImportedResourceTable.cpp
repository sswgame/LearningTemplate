#include "pch.h"

#include "Engine/Rendering/Renderer/Graph/RenderGraphImportedResourceTable.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"

namespace sw
{
    void RenderGraphImportedResourceTable::registerBuffer( const hashed_string& name, uint32 slot, const RHIStructuredBuffer& buffer, RenderGraphAccess initialAccess )
    {
        registerBufferEntry( Entry{ name, slot, buffer._buffer.getPacked(), RenderGraphViewableType::Buffer, initialAccess }, buffer );
    }

    void RenderGraphImportedResourceTable::registerGraphBuffer( const hashed_string& name, const RHIStructuredBuffer& buffer )
    {
        Entry entry{ name, 0, buffer._buffer.getPacked(), RenderGraphViewableType::Buffer };
        entry._bGraphOwned = true;
        registerBufferEntry( entry, buffer );
    }

    void RenderGraphImportedResourceTable::registerBufferEntry( Entry entry, const RHIStructuredBuffer& buffer )
    {
        // 크기 없는 버퍼는 받지 않는다 — 버퍼 보기(`RenderBufferInspector`)가 읽을 길이를 모르는 등록이 생기지 않게.
        const bool bNoSize = buffer._elementSize == 0 || buffer._capacityElements == 0;
        if ( buffer._buffer != nullptr && bNoSize )
        {
            SW_LOG_ERROR_ID( "RenderGraphImportedResourceTable.SizeMissing", "Frame resource '%#' slot %# was registered without an element size or capacity - the registration is ignored", entry._name.c_str(),
                             entry._slot );
            return;
        }
        entry._elementSize  = buffer._elementSize;
        entry._elementCount = buffer._capacityElements;
        entry._srv          = buffer._srv;
        entry._uav          = buffer._uav;
        registerEntry( entry );
    }

    void RenderGraphImportedResourceTable::registerTexture( const hashed_string& name, uint32 slot, RHITextureHandle texture, RenderGraphAccess initialAccess )
    {
        registerEntry( Entry{ name, slot, texture.getPacked(), RenderGraphViewableType::Texture, initialAccess } );
    }

    void RenderGraphImportedResourceTable::registerAttachment( const hashed_string& name, RHITextureHandle texture )
    {
        Entry entry{ name, 0, texture.getPacked(), RenderGraphViewableType::Texture };
        entry._bGraphOwned = true;
        registerEntry( entry );
    }

    void RenderGraphImportedResourceTable::registerEntry( const Entry& entry )
    {
        if ( entry._handle == 0 )
        {
            SW_LOG_ERROR_ID( "RenderGraphImportedResourceTable.InvalidHandle", "Frame resource '%#' slot %# was registered without a handle - its passes get no transitions", entry._name.c_str(), entry._slot );
            return;
        }
        vector<uint32>& listSlotEntry = _mapSlotEntry[entry._name];
        if ( entry._slot < listSlotEntry.size() && listSlotEntry[entry._slot] != constant::invalid_index::kUint32 )
        {
            // Reject: 프레임마다 다시 짓는 표라 먼저 것을 두고 그 프레임을 그린다(언리얼 RDG 도 같은 외부 자원을 두 번 들이면 먼저 것을 돌려준다).
            StringBuilder<constant::buffer::kMax256> slotName;
            slotName.appendFormat( "%#[%#]", entry._name.c_str(), entry._slot );
            RegistrationUtil::reportRejected( RegistrationResult::DuplicateName, "Frame resource slot", slotName.view(), nullptr, DuplicateNamePolicy::Reject );
            return;
        }
        // 그래프는 이름마다 상태 하나를 든다 — 칸마다 다른 처음 상태 · 종류면 한 전이로 모두를 옮길 수 없다. 앞 등록끼리는 이미 같으므로 하나(끝 칸은 늘 등록돼 있다)만 본다.
        const bool bFirst = listSlotEntry.empty();
        if ( bFirst == false )
        {
            const Entry& existing = _listEntry[listSlotEntry.back()];
            if ( existing._initialAccess != entry._initialAccess || existing._viewable != entry._viewable )
            {
                SW_LOG_ERROR_ID( "RenderGraphImportedResourceTable.SlotMismatch", "Frame resource '%#' slot %# differs from slot %# in type or initial access - the registration is ignored", entry._name.c_str(),
                                 entry._slot, existing._slot );
                return;
            }
        }
        const uint32 entryIndex = static_cast<uint32>( _listEntry.size() );
        if ( bFirst )
            _listFirstEntry.push_back( entryIndex );
        if ( entry._slot >= listSlotEntry.size() )
            listSlotEntry.resize( static_cast<size_t>( entry._slot ) + 1u, constant::invalid_index::kUint32 );
        listSlotEntry[entry._slot] = entryIndex;
        _listEntry.push_back( entry );
    }

    void RenderGraphImportedResourceTable::reset()
    {
        for ( const uint32 entryIndex : _listFirstEntry )
        {
            _mapSlotEntry[_listEntry[entryIndex]._name].clear();
        }
        _listEntry.clear();
        _listFirstEntry.clear();
    }

    const vector<uint32>* RenderGraphImportedResourceTable::findSlots( const hashed_string& name ) const
    {
        const auto it = _mapSlotEntry.find( name );
        return it != _mapSlotEntry.end() && it->second.empty() == false ? &it->second : nullptr;
    }

    const RenderGraphImportedResourceTable::Entry* RenderGraphImportedResourceTable::findEntry( const hashed_string& name, uint32 slot ) const
    {
        const vector<uint32>* pListSlot = findSlots( name );
        const bool            bNoSlot   = pListSlot == nullptr || slot >= pListSlot->size();
        if ( bNoSlot || ( *pListSlot )[slot] == constant::invalid_index::kUint32 )
            return nullptr;
        return &_listEntry[( *pListSlot )[slot]];
    }

    const RenderGraphImportedResourceTable::Entry* RenderGraphImportedResourceTable::findEntry( const hashed_string& name, uint32 slot, RenderGraphViewableType viewable ) const
    {
        const Entry* pEntry = findEntry( name, slot );
        return pEntry != nullptr && pEntry->_viewable == viewable ? pEntry : nullptr;
    }
} // namespace sw

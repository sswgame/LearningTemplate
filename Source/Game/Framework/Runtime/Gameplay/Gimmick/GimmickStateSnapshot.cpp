#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickStateSnapshot.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/Name/NameHashIndex.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"

namespace sw
{
    void GimmickStateSnapshot::collect( const GameObjectManager& manager )
    {
        _listEntry.clear();
        NameHashIndex<uint64> ownerIndex; // 같은 키의 다른 이름이면 되돌릴 때 엉뚱한 회로에 적용된다 — 공용 충돌 검사 색인으로 거절한다
        for ( GimmickComponent* pCircuit : manager.getComponentRegistry().getAll<GimmickComponent>() )
        {
            const GameObject* pOwner       = pCircuit->getOwner();
            const bool        bSkipCircuit = pOwner == nullptr || pCircuit->isPendingDestroy() || pCircuit->getCircuit().isBuilt() == false;
            if ( bSkipCircuit )
                continue;
            GimmickStateEntry entry;
            entry._ownerKey               = makeOwnerKey( pOwner->getName() );
            const expected<void> assigned = ownerIndex.assign( pOwner->getName().view(), entry._ownerKey );
            if ( assigned.has_value() == false )
            {
                SW_LOG_ERROR_ID( "Gimmick.OwnerKeyClash", "Logic circuit circuit owners '%#' share a state key - the later circuit is not collected; rename one", assigned.error().detail() );
                continue;
            }
            pCircuit->getCircuit().saveState( entry._state ); // 컴포넌트의 `_state` 사본은 그 컴포넌트가 스텝할 때만 갱신된다 — 회로를 직접 돌린 뒤에도 지금 상태를 싣는다
            entry._checkpoint = pCircuit->getCheckpoint();
            _listEntry.push_back( std::move( entry ) );
        }
        // 등록 순서에 기대지 않는다 — 키 순이라 같은 씬이면 늘 같은 묶음이다.
        VectorUtil::sort( _listEntry, Ascending<&GimmickStateEntry::_ownerKey>{} );
    }

    uint32 GimmickStateSnapshot::apply( GameObjectManager& manager, uint32* pOutSkippedCount ) const
    {
        // 씬의 회로를 키로 한 번 정렬해 두고 항목마다 이분 탐색한다(항목 수만큼 씬을 훑지 않는다). 같은 키가 둘이면 앞의 것이다.
        struct Live
        {
            uint64            _ownerKey;
            GimmickComponent* _pCircuit;
        };
        vector<Live> listLive;
        for ( GimmickComponent* pCircuit : manager.getComponentRegistry().getAll<GimmickComponent>() )
        {
            const GameObject* pOwner = pCircuit->getOwner();
            if ( pOwner != nullptr && pCircuit->isPendingDestroy() == false )
                listLive.push_back( Live{ makeOwnerKey( pOwner->getName() ), pCircuit } );
        }
        VectorUtil::sort<SortStability::Stable>( listLive, Ascending<&Live::_ownerKey>{} );

        uint32 applied = 0;
        uint32 skipped = 0;
        for ( const GimmickStateEntry& entry : _listEntry )
        {
            const auto liveIt = std::lower_bound( listLive.begin(), listLive.end(), entry._ownerKey, []( const Live& live, uint64 key )
            { return live._ownerKey < key; } );
            const bool bFound = liveIt != listLive.end() && liveIt->_ownerKey == entry._ownerKey;
            if ( bFound && liveIt->_pCircuit->restoreState( entry._state, entry._checkpoint ) )
                ++applied;
            else
                ++skipped;
        }
        if ( pOutSkippedCount != nullptr )
            *pOutSkippedCount = skipped;
        return applied;
    }

    bool GimmickStateSnapshot::write( vector<uint8>& outBytes ) const
    {
        BitWriter                   writer{ std::move( outBytes ) };
        [[maybe_unused]] const bool bWritten = LayoutSerializer::write( *this, writer );
        outBytes                             = writer.releaseBytes();
        if ( bWritten == false )
            outBytes.clear();
        return bWritten;
    }

    LayoutReadResult GimmickStateSnapshot::read( const uint8* pData, size_t size )
    {
        // BitReader 는 int32 바이트 수를 받는다. 그보다 큰 입력은 항목 상한으로도 나올 수 없는 크기다.
        if ( pData == nullptr || size > static_cast<size_t>( std::numeric_limits<int32>::max() ) )
            return LayoutReadResult::Truncated;
        return LayoutSerializer::read( pData, static_cast<int32>( size ), *this );
    }

    uint64 GimmickStateSnapshot::computeHash() const
    {
        BitWriter                   writer;
        [[maybe_unused]] const bool bWritten = LayoutSerializer::write( *this, writer );
        SW_ASSERT( bWritten ); // 항목 수는 kMaxEntryCount, 회로 상태는 populate · registerKind 가 상한 안으로 막았다
        Hasher builder;
        builder.add( writer.getBytes().data(), static_cast<size_t>( writer.getByteCount() ) );
        return builder.finish();
    }

    const GimmickStateEntry* GimmickStateSnapshot::findEntry( uint64 ownerKey ) const
    {
        return VectorUtil::findBy<&GimmickStateEntry::_ownerKey>( _listEntry, ownerKey );
    }
} // namespace sw

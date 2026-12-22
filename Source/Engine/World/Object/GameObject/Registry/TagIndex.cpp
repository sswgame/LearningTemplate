/**
 * @file TagIndex.cpp
 * @brief 태그 → 오브젝트 색인의 쓰기(칸 맞추기 · 빼기)입니다.
 */
#include "pch.h"

#include "Engine/World/Object/GameObject/Registry/TagIndex.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/World/Object/Component/TagComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    namespace
    {
        /** @brief @p tag 와 그 조상(태그 등록 표의 부모 사슬)의 id 를 @p inoutListKey 에 더합니다. */
        void appendTagKeys( const TagID& tag, vector<uint64>& inoutListKey )
        {
            for ( TagID key = tag; key.isValid(); key = TagRegistry::getParent( key ) )
            {
                inoutListKey.push_back( key.getID() );
            }
        }
    } // namespace
} // namespace sw

namespace sw
{
    TagIndex::TagIndex()
        : _mutex{}
        , _mapKeyToObject{}
        , _mapComponentToRecord{}
        , _listScratchKey{}
        , _listDirtyKey{}
        , _listSnapshot{}
        , _pPublished{ nullptr }
        , _generation{ 0 }
    {
        _listSnapshot.push_back( make_unique<Snapshot>() );
        _pPublished.store( _listSnapshot.back().get(), std::memory_order_release );
    }

    const TagIndex::Snapshot& TagIndex::acquireSnapshot() const
    {
        const Snapshot* pSnapshot = _pPublished.load( std::memory_order_acquire );
        if ( pSnapshot->_generation == _generation.load( std::memory_order_acquire ) )
            return *pSnapshot;
        // 쓰기는 같은 잠금 아래 표와 세대를 함께 바꾸므로, 잠금 안에서 본 세대가 표의 세대다. 먼저 잠근 질의가 냈으면 그것을 쓴다.
        ScopedLock<shared_mutex> lock{ _mutex };
        pSnapshot            = _pPublished.load( std::memory_order_relaxed );
        const uint64 current = _generation.load( std::memory_order_relaxed );
        if ( pSnapshot->_generation == current )
            return *pSnapshot;
        // 지난 스냅샷의 칸을 나눠 받고 바뀐 칸만 새로 복사한다(파일 머리말의 "세대 스냅샷").
        unique_ptr<Snapshot> fresh = make_unique<Snapshot>();
        fresh->_mapKeyToObject     = pSnapshot->_mapKeyToObject;
        fresh->_generation         = current;
        VectorUtil::sortUnique( _listDirtyKey );
        for ( const uint64 key : _listDirtyKey )
        {
            const auto workingIt = _mapKeyToObject.find( key );
            if ( workingIt == _mapKeyToObject.end() || workingIt->second.empty() )
                fresh->_mapKeyToObject.erase( key );
            else
                fresh->_mapKeyToObject.insert_or_assign( key, createBucketSnapshot( workingIt->second ) );
        }
        _listDirtyKey.clear();
        pSnapshot = fresh.get();
        _listSnapshot.push_back( std::move( fresh ) );
        _pPublished.store( pSnapshot, std::memory_order_release );
        return *pSnapshot;
    }

    void TagIndex::releaseRetiredSnapshots()
    {
        ScopedLock<shared_mutex> lock{ _mutex };
        if ( _listSnapshot.size() <= 1 )
            return;
        // 끝이 지금 낸 것이다(`acquireSnapshot` 이 끝에 더한다).
        unique_ptr<Snapshot> current = std::move( _listSnapshot.back() );
        _listSnapshot.clear();
        _listSnapshot.push_back( std::move( current ) );
    }

    void TagIndex::update( const TagComponent& tagComponent, GameObject* pOwner, const TagContainer& tags )
    {
        ScopedLock<shared_mutex> lock{ _mutex };
        _listScratchKey.clear();
        for ( const TagID& tag : tags.getTags() )
        {
            appendTagKeys( tag, _listScratchKey );
        }
        VectorUtil::sortUnique( _listScratchKey );

        const auto recordIt   = _mapComponentToRecord.find( &tagComponent );
        const bool bHasRecord = recordIt != _mapComponentToRecord.end();
        const bool bUnchanged = bHasRecord && recordIt->second._pOwner == pOwner && recordIt->second._listKey == _listScratchKey;
        if ( bUnchanged )
            return;
        if ( bHasRecord )
        {
            removeFromBucketsLocked( recordIt->second );
            _mapComponentToRecord.erase( recordIt );
        }
        if ( pOwner != nullptr && _listScratchKey.empty() == false )
        {
            for ( const uint64 key : _listScratchKey )
            {
                ++_mapKeyToObject[key][pOwner];
                _listDirtyKey.push_back( key );
            }
            _mapComponentToRecord.emplace( &tagComponent, Record{ pOwner, _listScratchKey } );
        }
        _generation.fetch_add( 1, std::memory_order_release );
    }

    void TagIndex::remove( const TagComponent& tagComponent )
    {
        ScopedLock<shared_mutex> lock{ _mutex };
        const auto               recordIt = _mapComponentToRecord.find( &tagComponent );
        if ( recordIt == _mapComponentToRecord.end() )
            return;
        removeFromBucketsLocked( recordIt->second );
        _mapComponentToRecord.erase( recordIt );
        _generation.fetch_add( 1, std::memory_order_release );
    }

    void TagIndex::findObjectsWithTags( const TagContainer& required, vector<GameObject*>& outListObject ) const
    {
        outListObject.clear();
        const vector<TagID>& listRequired = required.getTags();
        if ( listRequired.empty() )
            return;
        // 잠그지 않는다 — 스냅샷은 내면 고치지 않는다(파일 머리말의 "세대 스냅샷").
        const Snapshot&            snapshot  = acquireSnapshot();
        const vector<GameObject*>* pSmallest = nullptr;
        for ( const TagID& tag : listRequired )
        {
            const auto bucketIt = snapshot._mapKeyToObject.find( tag.getID() );
            if ( bucketIt == snapshot._mapKeyToObject.end() )
                return;
            if ( pSmallest == nullptr || bucketIt->second->size() < pSmallest->size() )
                pSmallest = bucketIt->second.get();
        }
        const bool bCheckOtherTags = listRequired.size() > 1;
        for ( GameObject* pObject : *pSmallest )
        {
            const bool bSkipObject = pObject->isPendingDestroy() || ( bCheckOtherTags && pObject->getTags().hasAllTags( required ) == false );
            if ( bSkipObject == false )
                outListObject.push_back( pObject );
        }
    }

    void TagIndex::removeFromBucketsLocked( const Record& record )
    {
        for ( const uint64 key : record._listKey )
        {
            _listDirtyKey.push_back( key );
            // 넣을 때 칸마다 한 번 세었다. 없으면 색인이 깨진 것이다.
            const auto bucketIt = _mapKeyToObject.find( key );
            SW_ASSERT( bucketIt != _mapKeyToObject.end() );
            if ( bucketIt == _mapKeyToObject.end() )
                continue;
            unordered_map<GameObject*, uint32>& bucket  = bucketIt->second;
            const auto                          ownerIt = bucket.find( record._pOwner );
            SW_ASSERT( ownerIt != bucket.end() );
            if ( ownerIt == bucket.end() )
                continue;
            if ( --ownerIt->second == 0 )
                bucket.erase( record._pOwner );
        }
    }

    shared_ptr<const vector<GameObject*>> TagIndex::createBucketSnapshot( const unordered_map<GameObject*, uint32>& bucket )
    {
        shared_ptr<vector<GameObject*>> pList = make_shared<vector<GameObject*>>();
        pList->reserve( bucket.size() );
        for ( const auto& entry : bucket )
        {
            pList->push_back( entry.first );
        }
        return pList;
    }
} // namespace sw

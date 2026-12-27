/**
 * @file EditorThumbnailMap.h
 * @brief 썸네일 캐시 둘(읽은 이미지 `EditorThumbnailCache` · 렌더한 그림 `EditorRenderedThumbnailCache`)이 함께 쓰는 항목 표입니다(ImGui 없음).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/LRUCache.h"
#include "Core/Container/string.h"
#include "Core/File/PathUtil.h"

namespace sw::editor
{
    /**
     * @class EditorThumbnailMap
     * @brief 경로 → 썸네일 표에 "보이는가"(마지막으로 찾은 프레임)와 용량을 더한 것입니다. 그림을 얻고 놓는 일은 캐시가 합니다.
     * @tparam TEntry 썸네일 하나. `uint64 _lastUsedFrame` 을 둔다 — 이 표만 쓴다.
     */
    template <typename TEntry>
    class EditorThumbnailMap final : public LRUCache<string, TEntry>
    {
    public:
        /** @brief 남겨 두는 최대 썸네일 수입니다. 넘으면 가장 오래 그리지 않은 것부터 놓습니다. */
        static constexpr uint32 kCapacity = 64;

        EditorThumbnailMap()
            : LRUCache<string, TEntry>{}
            , _lookupKey{}
            , _frame{ 0 }
        {
        }

        /** @brief 새 프레임을 셉니다. 카드를 그리기 전에 한 번 부릅니다. */
        void beginFrame() { ++_frame; }
        /** @brief 지난 그리기나 이번 그리기에서 카드가 찾았으면 true 입니다. */
        bool isVisible( const TEntry& entry ) const { return entry._lastUsedFrame + 1 >= _frame; }
        /** @brief @p assetID 의 항목을 이번 프레임에 쓴 것으로 표시해 돌려줍니다. 없으면 nullptr 이고, 접은 키는 `getLookupKey` 에 남습니다. */
        TEntry* findVisible( string_view assetID )
        {
            PathUtil::normalizePathInto( assetID, _lookupKey ); // 보이는 칸마다 프레임마다 부른다 — 키를 새로 할당하지 않는다
            TEntry* pEntry = this->touch( _lookupKey );
            if ( pEntry != nullptr )
                pEntry->_lastUsedFrame = _frame;
            return pEntry;
        }
        /** @brief 지난 `findVisible` 이 찾은 접은 키입니다. */
        const string& getLookupKey() const { return _lookupKey; }
        /** @brief 접은 키 @p key 에 항목을 넣고 이번 프레임에 쓴 것으로 표시합니다. */
        void insertVisible( const string& key, TEntry entry )
        {
            entry._lastUsedFrame = _frame;
            this->insertOrAssign( key, std::move( entry ) );
        }
        /** @brief 보이지 않는 것 가운데 오래된 것부터 용량까지 @p release 로 놓고 지웁니다. 보이는 수가 용량보다 많으면 잠시 넘칩니다. */
        template <typename Release>
        void evictOverCapacity( Release&& release )
        {
            while ( this->size() > kCapacity )
            {
                const auto itOldest = this->begin();
                if ( isVisible( itOldest->_value ) )
                    return;
                release( this->valueAt( itOldest ) );
                (void)this->erase( itOldest );
            }
        }

    private:
        string _lookupKey;
        uint64 _frame;
    };
} // namespace sw::editor

/**
 * @file LightAssetTable.h
 * @brief 빛이 경로로 가리키는 파일(IES 광도 · 렌즈 플레어)을 수집을 넘어 쥐는 표입니다. 처음 보는 경로는 워커가 읽습니다.
 * @details 쿠키 텍스처와 같은 규칙이다: 읽는 동안 그 빛은 파일 없이 그려지고, 캡처는 읽는 중인 수(`countLoading` → `RenderFramePacket::_pendingAssetCount`)를 기다린다.
 *          수집이 그 자리에서 읽으면 빛이 처음 켜진 프레임이 디스크를 기다린다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetLoadOperation.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

namespace sw
{
    /**
     * @class LightAssetTable
     * @brief 종류 @p TAsset 의 빛 파일 표입니다. 수집마다 `begin` → 빛마다 `findOrRequest` → `finish` 로 씁니다. 수집하는 스레드 하나만 만집니다.
     */
    template <typename TAsset>
    class LightAssetTable
    {
    public:
        /** @brief 이번 수집을 시작합니다(쓴 표시를 지운다). */
        void begin()
        {
            for ( Entry& entry : _listEntry )
            {
                entry._bUsed = SW_FALSE;
            }
        }

        /** @brief @p path 의 지금 판입니다. 처음 보는 경로면 읽기를 요청하고, 아직 읽는 중이거나 못 읽었으면 nullptr 입니다(오류는 로더가 한 번 남긴다). */
        [[nodiscard]] shared_ptr<const TAsset> findOrRequest( const hashed_string& path )
        {
            Entry* pEntry = VectorUtil::findBy<&Entry::_path>( _listEntry, path );
            if ( pEntry == nullptr )
            {
                pEntry        = &_listEntry.emplace_back();
                pEntry->_path = path;
                pEntry->_load = SharedAssetCache<TAsset>::request( path.view() );
            }
            pEntry->_bUsed = SW_TRUE;
            if ( pEntry->_load.isReady() )
            {
                pEntry->_ref = SharedAssetRef<TAsset>( pEntry->_load.get() ); // 핸들은 읽은 때의 판에 머문다 — 다시 읽힌 판을 보려면 참조로 쥔다
                pEntry->_load.reset();
            }
            return pEntry->_ref.snapshot();
        }

        /**
         * @brief 이번 수집을 끝냅니다. 못 읽었고 아무 빛도 쓰지 않은 경로는 놓아 다음에 다시 읽게 합니다.
         * @details 읽은 파일은 빛이 꺼져도 쥔다 — 놓으면 깜빡이는 빛이 켜질 때마다 읽는 몇 프레임 동안 파일 없이 그려진다.
         *          shortcut: 읽은 파일은 표가 사라질 때까지 남는다(파일 하나 수 KB). 프로젝트의 IES 가 수천 개가 되면 오래 안 쓴 칸을 지운다.
         *          shortcut: 못 읽은 파일은 고쳐도 그 경로를 쓰는 빛이 한 프레임이라도 빠질 때까지 다시 읽지 않는다. 에디터에서 자주 고치게 되면 다시 읽기 알림으로 칸을 지운다.
         */
        void finish()
        {
            (void)VectorUtil::removeIf( _listEntry, []( const Entry& entry )
            { return entry._bUsed == SW_FALSE && entry._load.hasFailed(); } );
        }

        /** @brief 이번 수집이 요청했지만 아직 읽는 중인 파일 수입니다. */
        [[nodiscard]] uint32 countLoading() const
        {
            return static_cast<uint32>( ContainerUtil::countIf( _listEntry, []( const Entry& entry )
            { return entry._bUsed == SW_TRUE && entry._load.isLoading(); } ) );
        }

    private:
        /** @brief 경로 하나의 파일입니다. 읽는 중 · 실패는 `_load` 가, 읽은 뒤는 `_ref` 가 든다. */
        struct Entry
        {
            hashed_string             _path; ///< 빛의 경로 열쇠(`AssetRef::getKey`) — 빛마다 프레임마다 견주므로 글이 아니라 열쇠다
            SharedAssetHandle<TAsset> _load;
            SharedAssetRef<TAsset>    _ref;
            uint8                     _bUsed{ SW_FALSE }; ///< 이번 수집에서 쓴 경로
        };

    private:
        vector<Entry> _listEntry;
    };
} // namespace sw

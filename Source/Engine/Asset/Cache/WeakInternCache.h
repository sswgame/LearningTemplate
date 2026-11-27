/**
 * @file WeakInternCache.h
 * @brief 코드로 짓는 값(내장 도형 · 9-슬라이스 메시 · 스프라이트 텍스처 인스턴스)을 키로 나눠 주는 표이자, 그 표를 에셋 캐시 레지스트리에 보이는 창구입니다.
 * @details 캐시는 종류마다 이름 있는 파생 타입(`kAssetKindName` 을 둔다)이고, `AssetManager` 가 내장 캐시로 만들어 소유합니다(`SW_BUILT_IN_ASSET_CACHE`).
 *          정적 창구는 `engine::getSubsystem<AssetManager>().getAssetCache<파생 타입>()` 으로 찾는다 — 예전에는 소유자 없는 엔진 수명 값(`ScopeOwned`)이었다. 그래서 진단
 *          (`getCachedCount`)과 종료 · 재초기화의 비우기(`clear`)가 경로 캐시와 같은 길을 탑니다. 키가 에셋 경로가 아니므로 핫 리로드로 다시 읽을
 *          것이 없습니다(`isCached` 는 false, `reload` 는 할 일이 없다) — 값이 기대는 파일(텍스처 · 머티리얼)은 그 파일의 캐시가 제자리로 다시 읽습니다.
 */
#pragma once
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/Cache/AssetCacheBase.h"
#include "Engine/Asset/Cache/WeakInternTable.h"
#include "Engine/Content/AssetID.h"

namespace sw
{
    /**
     * @class WeakInternCache
     * @brief `WeakInternTable` 하나를 들고 `AssetCacheBase` 로 보이는 캐시입니다. 종류마다 `kAssetKindName` 을 둔 파생 타입으로 씁니다.
     * @tparam KeyType   값을 정하는 키입니다.
     * @tparam ValueType 나눠 줄 값의 타입입니다.
     * @tparam KeyHash   키 해시 함수 객체입니다.
     */
    template <typename KeyType, typename ValueType, typename KeyHash = std::hash<KeyType>>
    class WeakInternCache : public AssetCacheBase
    {
    public:
        static constexpr bool kReloadable = false; ///< 파일에서 읽지 않는 값 표라 다시 읽을 것이 없다

        /** @param pKindName 레지스트리의 종류 이름입니다(정적 문자열). */
        explicit WeakInternCache( const utf8* pKindName )
            : AssetCacheBase{ CacheTracking::counted( pKindName ) } // 캐시는 에셋 매니저마다 하나라 엔진을 다시 세우면 다시 만들어진다 — 같은 칸을 이어 쓴다
            , _pKindName{ pKindName }
            , _table{}
        {
        }

        /**
         * @brief 그 키의 값을 나눠 받습니다. 처음이면 @p create( key ) 로 짓습니다(지을 수 없으면 nullptr). 워커에서 불러도 됩니다(잠급니다).
         * @details 짓는 쪽은 함수 객체라 키 밖의 입력(원본 메시 등)을 잡을 수 있다(`Mesh::acquireRigidSkinSource`).
         */
        template <typename CreateFunction>
        shared_ptr<ValueType> acquire( const KeyType& key, CreateFunction&& create )
        {
            shared_ptr<ValueType> live = _table.findLive( key );
            if ( live != nullptr )
            {
                getCacheStats().recordHit();
                return live;
            }
            getCacheStats().recordMiss();
            return _table.acquire( key, std::forward<CreateFunction>( create ) ); // 표가 한 번 더 찾는다(둘이 같은 키를 지으면 먼저 넣은 쪽을 받는다)
        }

        const utf8* getAssetKindName() const override { return _pKindName; }
        /** @brief 키가 에셋 경로가 아니라 늘 false 입니다. */
        bool isCached( string_view relativePath ) const override
        {
            (void)relativePath;
            return false;
        }
        /** @brief 지금 누가 쥔 값의 수입니다. */
        size_t getCachedCount() const override { return _table.countLive(); }
        /** @brief 쥔 값마다 `<종류>#<번호>`(키가 경로가 아니다) · 객체 크기 · 쥔 쪽 수 한 줄입니다. */
        void collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const override
        {
            uint32 index{ 0 };
            _table.forEachLive( [this, &outListEntry, &index]( const KeyType& /*key*/, const ValueType& /*value*/, uint32 referenceCount )
            {
                string path{ _pKindName };
                path += '#';
                StringUtil::appendNumber( path, index++ );
                outListEntry.push_back( AssetMemoryEntry{ std::move( path ), sizeof( ValueType ), 0, referenceCount } );
            } );
        }
        /** @brief 표를 비웁니다. 쥔 쪽의 값은 그대로이고, 다음 요청은 새로 짓습니다. */
        void clear() override
        {
            _table.clear();
            getCacheStats().recordClear();
        }

    private:
        const utf8*                                  _pKindName;
        WeakInternTable<KeyType, ValueType, KeyHash> _table;
    };
} // namespace sw

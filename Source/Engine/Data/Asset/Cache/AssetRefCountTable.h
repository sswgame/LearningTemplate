/**
 * @file AssetRefCountTable.h
 * @brief 경로마다 참조 수를 세는 캐시 표입니다. 쥔 쪽이 경로로 놓는 캐시(`TextureCache` · `MaterialCache` — `acquire` 가 날 포인터를 주고 `release( path )` 로 짝을 맞춘다)가 정책만 바꿔 씁니다.
 * @details 참조 수는 표만 바꾼다(칸의 `_refCount` 는 private). 그래서 0 아래로 되감기는 길과, 캐시마다 "0 이면 지운다" 조건을 따로 적는 길이 없다.
 *          요청마다 +1, 놓을 때마다 -1, 0 이면 내리는 꼴은 언리얼 `FStreamableHandle` · 유니티 Addressables `Release` 와 같다. 덧붙인 것은 늦은 해제와 고정이다:
 *          0 이 되었어도 다른 스레드가 올리는 중(로드 · 다시 읽기 · 밉 올리기)이면 지우지 않고 그 스레드가 끝날 때 `eraseIfUnused` 로 지우고,
 *          소유자가 고정한 칸(CPU 텍스처)은 남긴다. 다 올라온 칸(`canRetain`)은 0 이어도 바로 지우지 않고 `collectUnused` 가 유예 프레임 뒤에 지운다
 *          (그 사이 다시 잡으면 같은 값이다).
 *          `AssetLoadTable` 에 올리지 않은 까닭: 그 표는 다시 읽을 때 새 판 객체를 넣는 `shared_ptr` 공유 모델인데, 이 표를 쓰는 캐시는 같은 객체를 제자리에서
 *          바꾼다(텍스처는 bindless 번호를 지킨 채 밉 · 핸들을 바꾸고, 머티리얼은 같은 객체를 다시 초기화한다).
 *          잠그지 않는다 — 칸의 다른 상태와 같은 잠금 아래 있어야 해서 쓰는 캐시의 잠금 안에서 부른다.
 *
 *          정책 계약입니다.
 *          - `using Entry`: 캐시의 칸 상태(기본 생성)
 *          - `using Payload`: 칸을 지울 때 꺼내는 값(`takePayload`). 쓰는 쪽이 잠금을 놓은 뒤 놓는다(소멸자가 장치 · 다른 캐시를 부른다)
 *          - `static bool isBusy( const Entry& )`: 다른 스레드가 올리는 중이다(늦은 해제)
 *          - `static bool isPinned( const Entry& )`: 참조가 0 이어도 남긴다
 *          - `static bool canRetain( const Entry& )`: 참조가 0 이어도 유예 프레임 동안 남긴다(실패한 칸은 false — 다음 요청이 다시 시도한다)
 *          - `static Payload takePayload( Entry& )`
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Content/AssetIndex.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief `AssetRefCountTable::releaseReference` 의 결과입니다. */
    ENUM()
    enum class AssetReferenceRelease : uint8
    {
        NotFound,     ///< 표에 없다
        OverReleased, ///< 참조가 이미 0 이었다(쥔 수보다 많이 놓았다). 되감지 않고 그대로 둔다
        Referenced,   ///< 아직 쥔 쪽이 있다
        Deferred,     ///< 마지막 참조였지만 다른 스레드가 올리는 중이다. 그 스레드가 끝날 때 `eraseIfUnused` 로 지운다
        Pinned,       ///< 마지막 참조였지만 고정한 칸이라 남겼다. 무거운 자원을 내릴지는 쓰는 쪽이 정한다
        Erased,       ///< 마지막 참조라 칸을 지웠다. 꺼낸 값은 잠금 밖에서 놓는다
        Retained,     ///< 마지막 참조였지만 유예 동안 남겼다. `collectUnused` 가 지운다
    };

    /**
     * @class AssetRefCountTable
     * @brief 정책 @p TPolicy 의 칸을 경로로 찾고 참조 수로 수명을 정하는 표입니다(파일 머리말).
     */
    template <typename TPolicy>
    class AssetRefCountTable
    {
    public:
        using Entry   = typename TPolicy::Entry;
        using Payload = typename TPolicy::Payload;

        /** @brief 칸 하나입니다. 캐시의 칸 상태에 표만 바꾸는 참조 수를 붙였다. */
        class Slot final : public Entry
        {
        public:
            uint32 getRefCount() const { return _refCount; }

        private:
            friend class AssetRefCountTable;
            uint32 _refCount{ 0 };
            // 캐시의 `Entry` 칸 이름과 겹치면 private 이 기반 칸을 가려 컴파일되지 않는다
            uint32 _unusedCollectCount{ 0 };    ///< 아무도 쥐지 않은 채 지난 `collectUnused` 수
            bool   _bRetentionDropped{ false }; ///< 무효화(`dropRetention`) 때 있던 칸 — 마지막 참조를 놓으면 남기지 않는다
        };

        using Map            = unordered_map<string, Slot>;
        using iterator       = typename Map::iterator;
        using const_iterator = typename Map::const_iterator;

        iterator       find( const string& key ) { return _map.find( key ); }
        const_iterator find( const string& key ) const { return _map.find( key ); }
        iterator       begin() { return _map.begin(); }
        iterator       end() { return _map.end(); }
        const_iterator begin() const { return _map.begin(); }
        const_iterator end() const { return _map.end(); }
        size_t         size() const { return _map.size(); }

        /** @brief 칸을 찾고 없으면 빈 칸(참조 0)을 만듭니다. 참조는 세지 않는다(`addReference`). */
        Slot& getOrCreate( const string& key ) { return _map[key]; }

        /** @brief 참조를 하나 셉니다. */
        void addReference( Slot& slot )
        {
            ++slot._refCount;
            slot._unusedCollectCount = 0;
        }

        /** @brief 지금 있는 칸을 모두 남기지 않는 칸으로 표시합니다. 쥔 값이 낡았을 때(합성 문맥 · 도메인이 바뀜) 부르면 마지막 참조를 놓는 즉시 지워 다음 요청이 새로 읽는다. */
        void dropRetention()
        {
            for ( auto& [key, slot] : _map )
            {
                slot._bRetentionDropped = true;
            }
        }

        /** @brief 참조를 하나 놓습니다. 마지막 참조이고 바쁘지도 고정하지도 유예 대상도 아니면 칸을 지우고 값을 @p outErased 로 꺼냅니다. */
        AssetReferenceRelease releaseReference( const string& key, Payload& outErased )
        {
            const iterator it = _map.find( key );
            if ( it == _map.end() )
                return AssetReferenceRelease::NotFound;
            Slot& slot = it->second;
            if ( slot._refCount == 0 )
                return AssetReferenceRelease::OverReleased; // 부호 없는 수라 되감기면 다시는 0 에 닿지 못해 칸이 영영 남는다
            --slot._refCount;
            if ( slot._refCount > 0 )
                return AssetReferenceRelease::Referenced;
            if ( TPolicy::isBusy( slot ) )
                return AssetReferenceRelease::Deferred;
            if ( TPolicy::isPinned( slot ) )
                return AssetReferenceRelease::Pinned;
            if ( canRetain( slot ) )
            {
                _bMayHaveUnused = true;
                return AssetReferenceRelease::Retained;
            }
            outErased = TPolicy::takePayload( slot );
            _map.erase( it );
            return AssetReferenceRelease::Erased;
        }

        /** @brief 쥔 쪽이 없고 바쁘지도 고정하지도 않은 칸입니다. */
        static bool isUnused( const Slot& slot ) { return slot._refCount == 0 && TPolicy::isBusy( slot ) == false && TPolicy::isPinned( slot ) == false; }

        /** @brief 쓰지 않는 칸이면 지우고 값을 @p outErased 로 꺼냅니다(늦은 해제 — 올리는 스레드가 바쁜 표시를 내린 뒤 · 고정을 푼 뒤 부른다). 유예 대상이면 남깁니다. 지웠으면 true 입니다. */
        bool eraseIfUnused( iterator it, Payload& outErased )
        {
            if ( isUnused( it->second ) == false )
                return false;
            if ( canRetain( it->second ) )
            {
                _bMayHaveUnused = true;
                return false;
            }
            outErased = TPolicy::takePayload( it->second );
            _map.erase( it );
            return true;
        }

        /**
         * @brief 쓰지 않는 칸 가운데 이번이 @p graceFrames 번째 호출인 것(0 이면 모두)과 유예 대상이 아닌 것을 지우고 값을 @p outListErased 에 덧붙입니다.
         * @details 쥔 쪽이 없는 칸이 생긴 적이 없으면 훑지 않는다.
         */
        void collectUnused( uint32 graceFrames, vector<Payload>& outListErased )
        {
            if ( _bMayHaveUnused == false )
                return;
            _bMayHaveUnused = false;
            for ( iterator it = _map.begin(); it != _map.end(); )
            {
                Slot& slot = it->second;
                if ( isUnused( slot ) == false )
                {
                    // 올리는 중이라 아직 못 지우는 칸은 다음에 다시 본다. 고정한 칸은 고정을 푼 쪽이 `eraseIfUnused` 를 부른다 — 여기서 세면 프레임마다 표를 훑는다.
                    _bMayHaveUnused = _bMayHaveUnused || ( slot._refCount == 0 && TPolicy::isPinned( slot ) == false );
                    ++it;
                    continue;
                }
                if ( canRetain( slot ) && ++slot._unusedCollectCount < graceFrames )
                {
                    _bMayHaveUnused = true;
                    ++it;
                    continue;
                }
                outListErased.push_back( TPolicy::takePayload( slot ) );
                it = _map.erase( it );
            }
        }

        /** @brief 칸을 모두 지웁니다(종료). 쥔 쪽의 참조는 보지 않는다. */
        void clear()
        {
            _map.clear();
            _bMayHaveUnused = false;
        }

    private:
        static bool canRetain( const Slot& slot ) { return slot._bRetentionDropped == false && TPolicy::canRetain( slot ); }

    private:
        Map  _map;
        bool _bMayHaveUnused{ false }; ///< 쥔 쪽이 없는 칸이 있을 수 있다(`collectUnused` 가 훑을지)
    };

    /** @brief 경로 @p relativePath 의 칸이 @p table 에 있으면 true 입니다(`AssetCacheBase::isCached`). 표를 지키는 @p mutex 를 공유로 잠그고 본다. */
    template <typename TPolicy, typename TMutex>
    bool isCachedIn( const AssetRefCountTable<TPolicy>& table, TMutex& mutex, string_view relativePath )
    {
        if ( relativePath.empty() )
            return false;
        const string             key = AssetIndex::toCacheKey( relativePath );
        ScopedSharedLock<TMutex> lock{ mutex };
        return table.find( key ) != table.end();
    }

    /** @brief @p table 의 칸 수입니다(`AssetCacheBase::getCachedCount`). 표를 지키는 @p mutex 를 공유로 잠그고 센다. */
    template <typename TPolicy, typename TMutex>
    size_t countCachedIn( const AssetRefCountTable<TPolicy>& table, TMutex& mutex )
    {
        ScopedSharedLock<TMutex> lock{ mutex };
        return table.size();
    }
} // namespace sw

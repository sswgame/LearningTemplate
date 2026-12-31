/**
 * @file AssetCache.h
 * @brief 약한 참조 표(`WeakInternTable`) 하나를 들고 에셋 캐시 레지스트리에 보이는 캐시 템플릿입니다. 종류마다 다른 것은 정책 인자 한 벌에 적습니다.
 * @details 캐시 형식은 `AssetCache<정책>` 하나이고, 종류마다 다른 것(키 · 값 · 종류 이름 · 읽는 함수 · 다시 읽기)은 정책 구조체에만 둡니다(언리얼 `FStreamableManager` ·
 *          유니티 Addressables 의 형식별 캐시가 공용 틀 하나를 쓰는 자리). 종류 이름과 계측 칸 이름이 정책의 한 상수에서 나오므로, `getAssetCache<T>()` 가 찾는 이름과
 *          캐시가 레지스트리에 올린 이름이 어긋날 수 없습니다. 에셋 매니저가 내장 캐시로 만들어 소유합니다(`SW_BUILT_IN_ASSET_CACHE( id, AssetCache<정책> )`).
 *
 *          정책 계약입니다(`static_assert` 와 템플릿 인스턴스화가 빠진 칸을 컴파일 오류로 멈춘다).
 *          - `using KeyType` · `using ValueType`, `static constexpr const utf8* kAssetTypeName`, `static constexpr AssetCacheSource kSource`. 키 해시는 `DefaultHash<KeyType>` 이다(여러 칸 키는 `computeHash` 를 둔다)
 *          - `static constexpr MemoryTag kMemoryTag`: 값과 표를 세는 용도(`Unknown` 은 컴파일 오류). 캐시가 짓거나 읽는 동안 이 태그를 건다 — 처음 놓친 호출자의 용도로 잡히지 않는다
 *          - `kSource == AssetCacheSource::File` 이면 키는 에셋 경로(`string`)이고, 읽기 · 다시 읽기는 값 형식이 가진다(주인 우선):
 *            `static shared_ptr<ValueType> ValueType::loadFromAsset( const AssetID& )`(읽지 못하면 오류를 남기고 nullptr),
 *            `bool ValueType::reloadFromAsset( const AssetID& )`(쥔 값을 파일 값으로 바꾼다. 읽지 못하면 오류를 남기고 false, 값은 그대로),
 *            `uint32 ValueType::restoreFileValues()`(런타임에 바꾼 값을 마지막으로 읽은 파일 값으로 되돌리고 그 수를 돌려준다 — 게임 인스턴스 경계).
 *            함수 포인터 칸으로 받지 않는 것은 다른 이미지에서 dllimport 함수의 주소가 상수식이 아니기 때문이다.
 *
 *          적중 경로는 비가상 인라인입니다(해시 조회 하나 + 계측 칸 하나). 가상 함수는 레지스트리가 훑는 진단 · 비우기 · 다시 읽기뿐입니다.
 *          이 템플릿은 표 하나로 나눠 주는 약한 참조 캐시만 맡습니다(`load` 는 동기, 미리 읽기의 `pinAsset` 만 워커에서 읽는다). 읽는 길 · 수명이 다른 캐시는 `AssetCacheBase` 를 직접 잇고 표만 공용 템플릿을 씁니다 —
 *          공유 에셋 · 메시 · 프리팹 · UI 글은 진행 중 로드 표 `AssetLoadTable<정책>`, 텍스처 · 머티리얼은 참조 횟수 표 `AssetRefCountTable<정책>` 입니다(넣지 않는 까닭은 SharedAssetCache.h 머리말).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Data/Asset/Cache/WeakInternTable.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @enum AssetCacheSource @brief 캐시 값이 어디서 오는가입니다(`AssetCache` 정책의 `kSource`). 다시 읽기 · `isCached` · 메모리 줄의 이름이 이것으로 갈린다. */
    ENUM()
    enum class AssetCacheSource : uint8
    {
        Built, ///< 코드로 짓는 값이다(내장 도형 · 9-슬라이스 메시 · 스프라이트 텍스처 인스턴스). 키가 에셋 경로가 아니고, 짓는 함수는 `getOrCreate` 가 받는다
        File,  ///< 에셋 파일에서 읽는 값이다. 키는 에셋 경로이고 값 형식의 `loadFromAsset` 이 읽는다. 핫 리로드 · 합성 다시 읽기는 쥔 값을 제자리에서 바꾼다(`reloadFromAsset`)
    };

    /**
     * @class AssetCache
     * @brief 정책 @p TPolicy 의 키로 값을 나눠 주는 약한 참조 캐시입니다. 마지막으로 쥔 쪽이 놓으면 값도 사라지고, 다음 요청이 다시 짓거나 읽습니다. 워커에서 불러도 됩니다(표가 잠근다).
     * @tparam TPolicy 종류 한 벌의 정책입니다(파일 머리말의 계약).
     */
    template <typename TPolicy>
    class AssetCache final : public AssetCacheBase
    {
    public:
        using KeyType   = typename TPolicy::KeyType;
        using ValueType = typename TPolicy::ValueType;

        /** @brief 레지스트리의 종류 이름이자 계측 칸 이름입니다(`AssetManager::getAssetCache<T>()` 가 찾는다). */
        static constexpr const utf8*      kAssetTypeName = TPolicy::kAssetTypeName;
        static constexpr AssetCacheSource kSource        = TPolicy::kSource;
        /** @brief 값과 표를 세는 용도입니다(정책의 필수 칸). 짓기 · 읽기 · 다시 읽기가 이 태그 구간에서 돈다. */
        static constexpr MemoryTag kMemoryTag = TPolicy::kMemoryTag;
        /** @brief 파일에서 읽는 캐시만 핫 리로드 함수를 등록한다(`AssetCacheRegistrationUtil::getReloadFunction`). */
        static constexpr bool kReloadable = kSource == AssetCacheSource::File;
        static_assert( kSource == AssetCacheSource::Built || std::is_same_v<KeyType, string>, "a file asset cache is keyed by the asset path (string)" );
        static_assert( kMemoryTag != MemoryTag::Unknown, "an asset cache policy names the memory tag of its values (kMemoryTag)" );

        /** @brief 빈 표를 만들고 종류 이름의 계측 칸을 올립니다. 엔진을 다시 세워 캐시가 새로 서도 같은 칸을 이어 센다. */
        AssetCache()
            : AssetCacheBase{ AssetCacheBase::Tracking::counted( kAssetTypeName ) }
            , _table{ kMemoryTag }
        {
        }

        /**
         * @brief 그 키의 값을 나눠 받습니다(`AssetCacheSource::Built`). 처음이면 @p create( key ) 로 짓습니다(지을 수 없으면 nullptr).
         * @details 짓는 쪽은 함수 객체라 키 밖의 입력(원본 메시 등)을 잡을 수 있다(`Mesh::getOrCreateRigidSkinSource`).
         */
        template <typename CreateFunction>
        shared_ptr<ValueType> getOrCreate( const KeyType& key, CreateFunction&& create )
        {
            static_assert( kSource == AssetCacheSource::Built, "a file asset cache reads through its policy (load( assetID ))" );
            shared_ptr<ValueType> live = _table.findLive( key );
            if ( live != nullptr )
            {
                getCacheStats().recordHit();
                return live;
            }
            getCacheStats().recordMiss();
            return _table.getOrCreate( key, std::forward<CreateFunction>( create ) ); // 표가 한 번 더 찾는다(둘이 같은 키를 지으면 먼저 넣은 쪽을 받는다)
        }

        /** @brief 같은 경로의 값을 나눠 받습니다(`AssetCacheSource::File`). 처음이면 정책이 파일을 읽고, 읽지 못하면 nullptr 입니다(오류는 정책이 남긴다). */
        [[nodiscard]] shared_ptr<ValueType> load( const AssetID& assetID )
        {
            static_assert( kSource == AssetCacheSource::File, "a built asset cache needs a create function (getOrCreate( key, create ))" );
            const string          key{ assetID.view() };
            shared_ptr<ValueType> live = _table.findLive( key );
            if ( live != nullptr )
            {
                getCacheStats().recordHit();
                return live;
            }
            getCacheStats().recordMiss();
            const ScopedMemoryTag memoryScope{ kMemoryTag };
            shared_ptr<ValueType> loaded = ValueType::loadFromAsset( assetID );
            if ( loaded == nullptr )
                return nullptr;
            return _table.insertOrGetLive( key, std::move( loaded ) ); // 둘이 같은 경로를 함께 읽었으면 먼저 넣은 쪽을 받는다
        }

        /** @brief 지금 쥔 값입니다(`AssetCacheSource::File`). 없으면 nullptr 이고 파일을 읽지 않습니다(감시 값 · 진단). */
        [[nodiscard]] shared_ptr<ValueType> findLive( const AssetID& assetID ) const
        {
            static_assert( kSource == AssetCacheSource::File, "only a file asset cache is keyed by the asset path" );
            return _table.findLive( string{ assetID.view() } );
        }

        /** @brief 쥔 값이면 파일을 다시 읽어 제자리에서 바꿉니다(핫 리로드, `AssetCacheSource::File`). 아무도 쥐지 않으면 NotTracked, 읽지 못하면 지금 값을 지키고 Failed 입니다. */
        [[nodiscard]] ReloadResult reload( const AssetID& assetID )
        {
            const shared_ptr<ValueType> live = findLive( assetID );
            if ( live == nullptr )
                return ReloadResult::NotTracked;
            const ScopedMemoryTag memoryScope{ kMemoryTag }; // 처음 읽을 때와 같은 태그 — 다시 읽은 값도 같은 줄에서 센다
            return live->reloadFromAsset( assetID ) ? ReloadResult::Reloaded : ReloadResult::Failed;
        }

        const utf8* getAssetTypeName() const override { return kAssetTypeName; }
        /**
         * @brief 이 종류의 접미사를 가진 파일이면 워커에서 읽는 로드 작업을 토큰 겸 로드로 내줍니다(`AssetPin::_bWeak`) — 미리 읽기가 첫 사용 전에 읽고 쥔다.
         *        코드로 짓는 캐시(`Built`)와 다른 종류의 경로는 빈 토큰입니다.
         */
        AssetPin pinAsset( [[maybe_unused]] string_view relativePath ) override
        {
            if constexpr ( kSource == AssetCacheSource::File )
            {
                const AssetTypeRegistry::SuffixMatch match = AssetTypeRegistry::findSuffix( relativePath );
                if ( match.isMatched() == false || match._pType->_name != kAssetTypeName )
                    return {};
                const shared_ptr<LoadOperation> pOperation = sw::make_shared<LoadOperation>( *this, relativePath );
                AssetLoadOperation::startLoad( pOperation, TaskExecutionThread::Worker );
                return AssetPin{ pOperation, pOperation, true };
            }
            else
            {
                return {};
            }
        }
        /** @brief 그 경로의 값을 누가 쥐고 있으면 true 입니다. 키가 경로가 아닌 캐시(`Built`)는 늘 false 입니다. */
        bool isCached( [[maybe_unused]] string_view relativePath ) const override
        {
            if constexpr ( kSource == AssetCacheSource::File )
                return _table.findLive( string{ relativePath } ) != nullptr;
            else
                return false;
        }
        /** @brief 지금 누가 쥔 값의 수입니다. */
        size_t getCachedCount() const override { return _table.countLive(); }
        /** @brief 쥔 값마다 이름(`File` 은 경로, `Built` 는 `<종류>#<번호>`) · 객체 크기 · 쥔 쪽 수 한 줄입니다. */
        void collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const override
        {
            uint32 index{ 0 };
            _table.forEachLive( [&]( [[maybe_unused]] const KeyType& key, const ValueType& /*value*/, uint32 referenceCount )
            {
                if constexpr ( kSource == AssetCacheSource::File )
                {
                    outListEntry.push_back( AssetMemoryEntry{ key, sizeof( ValueType ), 0, referenceCount } );
                }
                else
                {
                    string path{ kAssetTypeName };
                    path += '#';
                    StringUtil::appendNumber( path, index++ );
                    outListEntry.push_back( AssetMemoryEntry{ std::move( path ), sizeof( ValueType ), 0, referenceCount } );
                }
            } );
        }
        /** @brief 표를 비웁니다. 쥔 쪽의 값은 그대로이고, 다음 요청은 새로 짓거나 읽습니다. */
        void clear() override
        {
            _table.clear();
            getCacheStats().recordClear();
        }
        /** @brief 쥔 값이면 합성 문맥이 바뀐 파일을 다시 읽어 제자리에서 바꿉니다(`AssetCacheSource::File`, 본문은 핫 리로드 `reload` 하나). 바꿨으면 true 입니다. */
        bool reloadComposed( [[maybe_unused]] string_view relativePath ) override
        {
            if constexpr ( kSource == AssetCacheSource::File )
                return reload( AssetID{ relativePath } ) == ReloadResult::Reloaded;
            else
                return false;
        }
        /** @brief 쥔 값마다 런타임에 바꾼 값을 파일 값으로 되돌립니다(`AssetCacheSource::File`). 코드로 짓는 값은 고치는 쪽이 없어 0 입니다. */
        size_t resetGameInstanceValues() override
        {
            size_t restoredCount{ 0 };
            if constexpr ( kSource == AssetCacheSource::File )
            {
                _table.forEachLive( [&restoredCount]( const KeyType& /*key*/, ValueType& value, uint32 /*referenceCount*/ )
                { restoredCount += value.restoreFileValues(); } );
            }
            return restoredCount;
        }

    private:
        /** @brief `pinAsset` 의 로드 작업입니다. 읽은 값을 쥐어 고정이 있는 동안 표에 남긴다. 캐시는 로드 작업보다 오래 산다(에셋 매니저가 내리기 전에 로드 작업을 기다린다). */
        class LoadOperation final : public AssetLoadOperation
        {
        public:
            LoadOperation( AssetCache& cache, string_view path )
                : AssetLoadOperation{ kAssetTypeName, path, kMemoryTag }
                , _pCache{ &cache }
                , _pValue{}
            {
            }

        protected:
            [[nodiscard]] expected<void> runLoad() override
            {
                _pValue = _pCache->load( AssetID{ getPath() } );
                if ( _pValue != nullptr )
                    return {};
                return unexpected( Error{ Error::Type::InvalidArgument, "the asset could not be read (the loader logged why)", getPath() } );
            }

        private:
            AssetCache*           _pCache;
            shared_ptr<ValueType> _pValue;
        };

        WeakInternTable<KeyType, ValueType> _table;
    };
} // namespace sw

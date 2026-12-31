/**
 * @file SharedAssetLoadOperation.h
 * @brief 공유 에셋 로드 하나의 공유 상태(`SharedAssetCache<에셋>::request` 의 핸들이 가리킨다)입니다.
 * @details 캐시 템플릿(`SharedAssetCache.h`)과 나눴다 — 캐시를 선언만 하는 종류 헤더 · `load` 만 쓰는 TU 는 로드 핸들 정의(`AssetHandle.h`)를 끌지 않는다.
 *          핸들(`SharedAssetHandle<에셋>`)을 값으로 들거나 `request` 를 부르는 쪽이 이 헤더를 포함한다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/File/PathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryTag.h"

#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"

namespace sw
{
    /** @brief `SharedAssetLoadOperation` 이 종류가 함께 읽을 에셋을 적는지 묻는 형식 특성입니다. 템플릿이 쓰므로 헤더에 둔다. */
    namespace internal
    {
        template <typename TAsset, typename = void>
        struct HasReferencedAssetPaths : std::false_type
        {
        };
        template <typename TAsset>
        struct HasReferencedAssetPaths<TAsset, std::void_t<decltype( std::declval<const TAsset&>().collectReferencedAssetPaths( std::declval<vector<string>&>() ) )>> : std::true_type
        {
        };
    } // namespace internal

    /**
     * @class SharedAssetLoadOperation
     * @brief 공유 에셋 로드 하나의 공유 상태입니다. 로드 단계에서 파일을 읽어 표에 넣습니다(완료 단계 없음 — 디바이스를 쓰지 않습니다).
     */
    template <typename TAsset>
    class SharedAssetLoadOperation final : public AssetLoadOperation
    {
    public:
        using AssetType = const TAsset;

        SharedAssetLoadOperation( const utf8* pTypeName, string_view path, MemoryTag memoryTag )
            : AssetLoadOperation{ pTypeName, path, memoryTag }
            , _pAsset{}
        {
        }

        /** @brief 읽은 에셋입니다. `Ready` 일 때만 값이 있습니다(`AssetHandle::get` 이 상태를 본다). */
        const shared_ptr<const TAsset>& getAsset() const { return _pAsset; }
        /** @brief 종류가 `collectReferencedAssetPaths( vector<string>& ) const` 를 가지면 그것이 적는 경로입니다. 없는 종류는 적지 않습니다. */
        void collectReferencedAssetPaths( vector<string>& inoutListPath ) const override
        {
            if constexpr ( internal::HasReferencedAssetPaths<TAsset>::value )
            {
                if ( _pAsset != nullptr )
                    _pAsset->collectReferencedAssetPaths( inoutListPath );
            }
            else
            {
                AssetLoadOperation::collectReferencedAssetPaths( inoutListPath );
            }
        }

    protected:
        [[nodiscard]] expected<void> runLoad() override
        {
            if ( SharedAssetCache<TAsset>::loadIntoTable( getPath(), _pAsset ) )
                return {};
            return unexpected( Error{ Error::Type::InvalidArgument, "the asset could not be read (the loader logged why)", getPath() } );
        }

    private:
        friend class AssetLoadTable<SharedAssetLoadPolicy<TAsset>>; // 적중은 읽지 않고 `_pAsset` 을 채워 `Ready` 로 만든다

        shared_ptr<const TAsset> _pAsset;
    };

    /**
     * @struct SharedAssetLoadPolicy
     * @brief 공유 에셋 캐시의 표(`AssetLoadTable`) 정책입니다. 값은 `const` 라 나눠 준 객체를 제자리에서 바꿀 길이 없고, 요청 인자는 종류 이름과 메모리 태그입니다.
     */
    template <typename TAsset>
    struct SharedAssetLoadPolicy
    {
        using ValueType                            = const TAsset;
        using LoadOperation                        = SharedAssetLoadOperation<TAsset>;
        static constexpr AssetRetention kRetention = AssetRetention::Weak;

        /**
         * @brief 표의 키입니다. 핫 리로드가 같은 칸을 찾도록 구분자를 맞춥니다.
         * @details 참조는 GUID 를 지금 경로로 풀어 온다(`AssetRefBase` · `DataPath`). 한 에셋의 경로는 하나라 옮긴 에셋이 두 칸에 오르지 않는다.
         */
        static string                    makeKey( string_view path ) { return PathUtil::normalizeSeparators( path ); }
        static shared_ptr<LoadOperation> createOperation( string_view path, const utf8* pTypeName, MemoryTag memoryTag ) { return sw::make_shared<LoadOperation>( pTypeName, path, memoryTag ); }
        static void                      joinLoading( LoadOperation& /*operation*/, const utf8* /*pTypeName*/, MemoryTag /*memoryTag*/ ) {}
        static bool                      acceptLive( ValueType& /*live*/, const utf8* /*pTypeName*/, MemoryTag /*memoryTag*/ ) { return true; }
    };
} // namespace sw

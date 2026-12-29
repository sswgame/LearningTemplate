/**
 * @file MaterialTintTable.h
 * @brief 종류 × 상태마다 색 인스턴스 하나를 미리 만들어 둔 표입니다. 유닛 · 일꾼 뷰가 병렬 틱에서 번호로 고릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"

namespace sw
{
    class Material;
    class MaterialInstance;

    /**
     * @class MaterialTintTable
     * @brief 만들기(`build`)는 게임 스레드에서 한 번, 찾기(`find`)는 병렬 틱에서도 됩니다.
     * @details 인스턴스는 색 캐시(`MaterialTintCache`)가 만들어 같은 색을 나눠 쓴다. 번호의 뜻(종류 × 상태 수 + 상태)은 쓰는 뷰가 정한다.
     */
    class SW_KIT_BASE_CLIENT_API MaterialTintTable
    {
    public:
        /** @brief 번호 0 부터 @p count 까지 @p computeColor( 번호 ) 의 색으로 인스턴스를 만듭니다. */
        template <typename TComputeColor>
        void build( MaterialTintCache& cache, Material* pMaterial, int32 count, const TComputeColor& computeColor )
        {
            _listInstance.clear();
            _listInstance.reserve( static_cast<size_t>( count ) );
            for ( int32 index = 0; index < count; ++index )
            {
                _listInstance.push_back( cache.getOrCreateInstance( pMaterial, computeColor( index ) ) );
            }
        }
        /** @brief 번호의 인스턴스입니다. 아직 만들지 않았거나 범위 밖이면 비어 있습니다. */
        const shared_ptr<MaterialInstance>& find( int32 index ) const;
        /** @brief 아직 만들지 않았으면 true 입니다. */
        [[nodiscard]] bool empty() const { return _listInstance.empty(); }
        void               clear() { _listInstance.clear(); }

    private:
        vector<shared_ptr<MaterialInstance>> _listInstance;
    };
} // namespace sw

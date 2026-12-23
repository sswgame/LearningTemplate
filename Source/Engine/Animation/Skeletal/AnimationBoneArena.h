/**
 * @file AnimationBoneArena.h
 * @brief 애니메이션 유닛의 본 수 크기 배열(포즈 · 모델 공간 행렬 · 스킨 팔레트)을 고정 페이지에 모아 두는 아레나입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    class PoolAllocator;

    /**
     * @class AnimationBoneArena
     * @brief 블록 크기마다 고정 페이지 풀(`PoolAllocator`) 하나를 두고 내줍니다. 페이지는 옮기지 않으므로 준 주소는 `free` 까지 그대로입니다.
     * @details 본 수가 같은 유닛의 블록이 한 페이지에 잇달아 놓인다. 언리얼 애님 임시 메모리는 `FMemStack` 이지만, 여기 배열은 프레임을 넘어 살아
     *          크기별 풀을 쓴다.
     */
    class SW_API AnimationBoneArena
    {
    public:
        /** @brief 블록 시작 주소의 정렬입니다(`float4x4` · `quaternion` 이 요구하는 값 이상). */
        static constexpr size_t kAlignment = 16;
        /** @brief 페이지 하나의 목표 크기입니다. 블록이 커도 `kMinBlocksPerPage` 개는 담습니다. */
        static constexpr size_t kPageBytes        = 64 * constant::memory::kBytesPerKilobyte;
        static constexpr uint32 kMinBlocksPerPage = 4;

        AnimationBoneArena();
        ~AnimationBoneArena();
        AnimationBoneArena( const AnimationBoneArena& )            = delete;
        AnimationBoneArena& operator=( const AnimationBoneArena& ) = delete;

        /** @brief @p byteSize(> 0) 바이트를 `kAlignment` 정렬로 내줍니다. 못 잡으면 멈춥니다. 어느 스레드에서든 부를 수 있습니다. */
        [[nodiscard]] void* allocate( size_t byteSize );
        /** @brief `allocate` 가 준 블록을 같은 크기로 돌려줍니다. 어느 스레드에서든 부를 수 있습니다. */
        void free( void* pBlock, size_t byteSize );

    private:
        struct SizeClass
        {
            size_t                    _blockBytes{ 0 };
            unique_ptr<PoolAllocator> _pPool{};
        };

        /** @brief 크기 클래스의 풀을 찾거나 만듭니다. 풀 객체는 옮겨지지 않습니다. */
        PoolAllocator& getOrCreatePool( size_t byteSize );

    private:
        mutex                            _mutex;
        vector<SizeClass> _listSizeClass SW_GUARDED_BY( _mutex );
    };

    /**
     * @class AnimationBoneBlock
     * @brief 블록 하나의 소유입니다. 아레나가 있으면 아레나를 붙잡아 블록보다 먼저 사라지지 못하게 하고, 없으면 힙에서 잡습니다. 이동만 됩니다.
     */
    class SW_API AnimationBoneBlock
    {
    public:
        AnimationBoneBlock() = default;
        /** @brief @p byteSize 바이트를 잡습니다. 0 이면 아레나만 기억합니다. */
        AnimationBoneBlock( const shared_ptr<AnimationBoneArena>& pArena, size_t byteSize );
        ~AnimationBoneBlock() { release(); }
        AnimationBoneBlock( AnimationBoneBlock&& other ) noexcept { swap( other ); }
        AnimationBoneBlock& operator=( AnimationBoneBlock&& other ) noexcept
        {
            swap( other );
            return *this;
        }
        AnimationBoneBlock( const AnimationBoneBlock& )            = delete;
        AnimationBoneBlock& operator=( const AnimationBoneBlock& ) = delete;

        uint8*                                data() const { return _pData; }
        size_t                                size() const { return _byteSize; }
        const shared_ptr<AnimationBoneArena>& getArena() const { return _pArena; }
        void                                  swap( AnimationBoneBlock& other ) noexcept;

    private:
        void release() noexcept;

    private:
        shared_ptr<AnimationBoneArena> _pArena{};
        uint8*                         _pData{ nullptr };
        size_t                         _byteSize{ 0 };
    };

    /**
     * @class AnimationMatrixArray
     * @brief 본 수만큼의 `float4x4` 배열입니다(모델 공간 행렬 · 스킨 팔레트). `vector<float4x4>` 처럼 쓰되 저장소가 아레나 블록입니다.
     * @warning 용량을 넘는 `resize` 와 `setArena` 는 주소를 바꿉니다. `data()` · `view()` 를 그 너머로 들고 있지 않습니다.
     */
    class SW_API AnimationMatrixArray
    {
    public:
        AnimationMatrixArray()                                         = default;
        AnimationMatrixArray( const AnimationMatrixArray& )            = delete;
        AnimationMatrixArray& operator=( const AnimationMatrixArray& ) = delete;

        /** @brief 저장소를 @p pArena 로 옮깁니다(nullptr 이면 힙). 원소는 남습니다. */
        void setArena( const shared_ptr<AnimationBoneArena>& pArena );
        /** @brief 원소 수를 바꿉니다. 새 원소는 단위 행렬이고, 줄여도 용량은 남습니다. */
        void resize( size_t count );

        size_t               size() const { return _count; }
        bool                 empty() const { return _count == 0; }
        float4x4*            data() { return reinterpret_cast<float4x4*>( _block.data() ); }
        const float4x4*      data() const { return reinterpret_cast<const float4x4*>( _block.data() ); }
        float4x4&            operator[]( size_t index ) { return data()[index]; }
        const float4x4&      operator[]( size_t index ) const { return data()[index]; }
        span<const float4x4> view() const { return span<const float4x4>( data(), _count ); }

    private:
        void reallocate( const shared_ptr<AnimationBoneArena>& pArena, size_t capacity );

    private:
        AnimationBoneBlock _block{};
        size_t             _count{ 0 };
    };
} // namespace sw

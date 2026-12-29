/**
 * @file GPUTransparentSorter.h
 * @brief 투명 큐의 그리기 순서(정렬 레이어 키, 깊이, 후보 번호)를 정하는 규칙과 정렬 작업 배열을 가집니다.
 * @details `GPUSceneBuilder` 가 값 멤버로 두고 직접 부릅니다(가상 호출 없음). 키를 채우는 일은 후보를 아는 빌더가 하고,
 *          여기는 비교 규칙, 정렬 전략(삽입 정렬 → std::sort), 추가 뷰의 순번 테이블을 맡습니다. GPU 도 씬도 모릅니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Concurrency/Queue/SharedVectorPool.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @enum TransparentDrawBand
     * @brief 반투명 그리기의 띠입니다 — 장면 색 사본을 읽는 굴절(`Material::usesSceneColorCopy`)이 먼저다. 차례 · 레이어 · 깊이는 띠 안의 순서다.
     * @details 사본은 반투명 전체 앞에 떠 둔 것이라 굴절 면보다 먼저 그려진 반투명은 굴절 너머로 사라진다. 차례(renderQueue)를 손으로 적던 규칙을 띠가 대신한다
     *          (유니티 HDRP 의 굴절 앞 · 뒤 반투명, 언리얼은 굴절을 반투명 뒤의 왜곡 패스로 미룬다).
     */
    ENUM()
    enum class TransparentDrawBand : uint8
    {
        ReadsSceneCopy, ///< 굴절(물 · 유리) — 사본 위에 먼저 그린다
        Ordinary,       ///< 그 밖의 반투명 · 입자
    };

    /**
     * @struct GPUTransparentSortKey
     * @brief 투명 정렬 키(머티리얼의 그리기 순서, 정렬 레이어 키, 깊이, 후보 인덱스)입니다. 정렬 전에 한 번 계산해 둡니다.
     * @details 깊이는 정렬 축이 영벡터면 카메라까지의 거리², 아니면 그 축 위의 깊이(카메라 기준)입니다. 둘 다 클수록 먼저 그립니다.
     */
    struct GPUTransparentSortKey
    {
        uint32              _sortKey{ 0 };
        float32             _depth{ 0.0f };
        uint32              _candidateIndex{ 0 };
        int32               _renderQueue{ 0 };                          ///< `Material::getRenderQueue`. 입자는 0 이다
        TransparentDrawBand _drawBand{ TransparentDrawBand::Ordinary }; ///< 차례보다 앞선 첫 키. 입자는 Ordinary 다

        /** @brief 띠 · 차례 · 레이어 키 순으로 견줍니다. 먼저 그리면 음수, 같으면 0 입니다(깊이 · 후보 번호는 보지 않는다). 정렬 루프가 원소마다 부르므로 인라인입니다. */
        int32 compareLayer( const GPUTransparentSortKey& other ) const
        {
            if ( _drawBand != other._drawBand )
                return _drawBand < other._drawBand ? -1 : 1;
            if ( _renderQueue != other._renderQueue )
                return _renderQueue < other._renderQueue ? -1 : 1;
            if ( _sortKey != other._sortKey )
                return _sortKey < other._sortKey ? -1 : 1;
            return 0;
        }
    };

    /**
     * @class GPUTransparentSorter
     * @brief 투명 정렬의 규칙과 작업 배열입니다. 게임 스레드 전용입니다.
     */
    REFLECT( DevReflect )
    class SW_API GPUTransparentSorter
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief 투명 정렬이 삽입 정렬로 버틸 수 있는 이동 예산입니다(원소당 이동 횟수).
         * @details 한 프레임에 조금씩 움직이는 씬은 뒤집힌 쌍이 원소 수보다 훨씬 적습니다. 이 예산을 넘는 프레임(카메라가 크게
         *          돌았거나 나누기를 다시 했을 때)은 삽입 정렬을 멈추고 std::sort 가 마저 합니다. 최악의 경우 N log N 에 예산만큼 더한 값입니다.
         */
        static constexpr size_t kTransparentInsertionMovesPerElement = 8;

        /**
         * @brief 투명 정렬 순서입니다. 그리기 순서가 작은 것, 정렬 레이어 키가 작은 것, 깊이가 큰 것(먼 것), 후보 인덱스가 작은 것 순입니다. 전순서입니다.
         * @details 깊이가 같으면 후보 인덱스(등록 순서)로 가르므로 같은 Z 의 스프라이트가 카메라를 따라 앞뒤가 뒤집히지 않습니다.
         *          정렬 루프가 원소마다 부르므로 헤더에 둡니다(인라인).
         */
        static bool isDrawnBefore( const GPUTransparentSortKey& keyA, const GPUTransparentSortKey& keyB )
        {
            const int32 layerOrder = keyA.compareLayer( keyB );
            if ( layerOrder != 0 )
                return layerOrder < 0;
            if ( keyA._depth != keyB._depth )
                return keyA._depth > keyB._depth;
            return keyA._candidateIndex < keyB._candidateIndex;
        }
        /**
         * @brief 입자 그리기마다 투명 배치 순서 안의 자리를 정합니다(메시 투명과 입자의 교차 정렬).
         * @param listBatchHeadKey 그리는 순서로 놓인 배치마다 가장 먼저 그리는 인스턴스의 키. 순서가 `isDrawnBefore` 와 맞아야 한다(정렬된 꼬리를 자른 배치라 그렇다).
         *                         키를 모르는 배치(꼬리 밖)는 `kNoBatchHeadLayer` 레이어로 둔다 — 모든 입자가 그 앞에 선다.
         * @param listParticleKey  `isDrawnBefore` 로 정렬된 입자 키. 후보 번호 칸이 입자 그리기 번호다.
         * @param outListSlot      입자 키 순서의 자리(앞 내용은 지운다)
         */
        static void placeParticles( vector_reference<const GPUTransparentSortKey> listBatchHeadKey, vector_reference<const GPUTransparentSortKey> listParticleKey,
                                    vector<GPUTransparentParticleSlot>& outListSlot );
        /** @brief 첫 인스턴스의 키를 모르는 배치에 주는 레이어 키입니다. 어떤 입자보다도 뒤에 그린다. */
        static constexpr uint32 kNoBatchHeadLayer = MathUtil::kMaxUInt32;
        /** @brief 첫 인스턴스의 키를 모르는 배치의 키입니다(레이어만 `kNoBatchHeadLayer`). 주 뷰와 추가 뷰의 머리 키 채우기가 같이 쓴다. */
        static GPUTransparentSortKey makeNoBatchHeadKey()
        {
            GPUTransparentSortKey key;
            key._sortKey = kNoBatchHeadLayer;
            return key;
        }
        /** @brief 깊이를 축 위의 거리로 재면 true 입니다. 축이 영벡터면 눈까지의 거리 제곱을 쓴다(입자 GPU 정렬은 이 판정을 매개변수로 싣는다). */
        static bool usesAxis( const float3& axis ) { return axis.getLengthSquared() > MathUtil::kEpsilon; }
        /** @brief 투명 정렬의 깊이입니다. 메시 투명 후보와 입자 CPU 정렬이 같은 규칙을 쓴다. 원소마다 부르므로 헤더에 둔다(인라인). */
        static float32 computeDepth( const float3& center, const float3& eye, const float3& axis )
        {
            return usesAxis( axis ) ? ( center - eye ).dot( axis ) : float3::getDistanceSquared( center, eye );
        }
        /**
         * @brief 투명 인스턴스 하나의 정렬 키를 채웁니다. 주 뷰(`GPUSceneBuilder::sortTransparent`)와 추가 뷰가 같은 규칙을 씁니다.
         * @details 키를 채우는 루프가 원소마다 부르므로 헤더에 둡니다(인라인).
         *          NaN · 무한 깊이(망가진 월드 행렬)는 0 으로 고정한다. NaN 이 비교에 들어가면 `isDrawnBefore` 의 엄격 약순서가 깨져 `std::sort` 가 정의되지 않은 동작이 된다.
         */
        static GPUTransparentSortKey makeTransparentSortKey( uint32 sortLayer, const float3& center, const float3& eye, const float3& axis, uint32 orderIndex )
        {
            GPUTransparentSortKey key;
            key._sortKey        = sortLayer;
            const float32 depth = computeDepth( center, eye, axis );
            key._depth          = MathUtil::isFinite( depth ) ? depth : 0.0f;
            key._candidateIndex = orderIndex;
            return key;
        }

        /**
         * @brief 투명 정렬의 깊이를 측정할 축입니다. 영벡터면 카메라까지의 거리를 씁니다(`GPUSceneBuilder::setTransparentSortAxis`).
         */
        void setAxis( const float3& axis ) { _axis = axis; }
        /** @brief 투명 정렬의 깊이 축입니다. 영벡터면 거리를 씁니다. */
        const float3& getAxis() const { return _axis; }

        /**
         * @brief 주 뷰 정렬의 키 배열을 count 개로 맞추고 돌려줍니다. 부르는 쪽이 원소마다 키를 채운 뒤 `sortKeys` 를 부릅니다.
         * @details 배열은 프레임을 넘어 재사용합니다(프레임당 할당이 없습니다).
         */
        vector<GPUTransparentSortKey>& resizeKeys( size_t count );
        /**
         * @brief 채워 둔 키를 정렬하고, 정렬된 후보 인덱스를 outListCandidateIndex 의 앞 (키 수)개에 씁니다.
         * @details 키 배열의 지금 순서에서 출발합니다. 지난 프레임 순서로 키를 채웠다면 삽입 정렬은 (원소 수 + 뒤집힌 쌍 수)에 비례합니다.
         *          이동 횟수가 원소당 `kTransparentInsertionMovesPerElement` 를 넘으면 std::sort 로 넘어갑니다. 순서는 전순서이므로 어느 쪽이든 결과가 같습니다.
         *          outListCandidateIndex 는 키 수 이상의 크기여야 합니다(재할당하지 않습니다).
         */
        void sortKeys( vector<uint32>& outListCandidateIndex );

        /** @brief 추가 뷰 정렬의 키 배열을 count 개로 맞추고 돌려줍니다. 뷰마다 다시 씁니다. 키의 후보 인덱스 필드에는 꼬리 번호를 넣습니다. */
        vector<GPUTransparentSortKey>& resizeViewKeys( size_t count );
        /**
         * @brief 채워 둔 추가 뷰 키(꼬리 번호 순)로 그 뷰의 투명 순서를 만듭니다.
         * @details 꼬리 전체를 정렬해 꼬리 번호마다 순번을 매기고, 배치 순서(배치마다 가장 먼저 그릴 인스턴스의 순번 순, 같으면 원래 순서)를 만듭니다.
         *          꼬리 안에 온전히 들지 않는 배치는 순서만 따릅니다. 배치 안의 순서는 여기서 정하지 않는다 — 컬링이 돌면 GPU 정렬이 순번으로 되돌리고,
         *          컬링이 없는 백엔드는 RT 가 `computeViewTailSlots` 로 만든다(같은 일을 두 번 하지 않는다).
         *          @p listParticleKey(이 뷰의 시점으로 정렬한 입자 키)는 배치마다 가장 먼저 그릴 인스턴스의 키와 비교해 자리를 받습니다(`placeParticles`).
         */
        GPUViewTransparentOrder updateViewOrder( uint64 viewID, uint32 tailBase, vector_reference<const GPUMeshBatch> listBatch,
                                                 vector_reference<const GPUTransparentSortKey> listParticleKey );

        /**
         * @brief 순번 표로 배치 안을 다시 놓은 꼬리 인스턴스 번호(전역)를 만듭니다 — 컬링이 없는 백엔드의 인스턴스 슬롯 스트림 꼬리입니다.
         * @details 컬링이 도는 백엔드는 같은 일을 instance_sort.hlsl 이 가시 목록 위에서 한다(키 = 순번). 그래서 이 함수는 RT 가 컬링이 없을 때만 부른다.
         *          꼬리 안에 온전히 들지 않는 배치는 제자리(꼬리 번호 순)로 둔다. 같은 순번은 없다(순번은 꼬리의 순열이다).
         * @param listRank        꼬리 번호마다 이 뷰의 순번(`GPUViewTransparentOrder::_pListRank`)
         * @param outListTailSlot 꼬리 길이만큼 채운다(앞 내용은 지운다)
         */
        static void computeViewTailSlots( vector_reference<const uint32> listRank, uint32 tailBase, vector_reference<const GPUMeshBatch> listBatch, vector<uint32>& outListTailSlot );

    private:
        /**
         * @brief 메시 투명 배치(첫 인스턴스의 키)를 입자 그리기(방출기 위치의 키)보다 먼저 그리면 true 입니다. 레이어 키와 깊이가 같으면 배치가 먼저입니다.
         * @details 두 키의 후보 번호는 서로 다른 목록의 번호라 비교하지 않는다. 그래서 같은 레이어 · 깊이의 순서는 "메시 먼저" 로 고정한다(결정적).
         */
        FUNCTION( TestCallable )
        static bool isBatchDrawnBeforeParticle( const GPUTransparentSortKey& batchKey, const GPUTransparentSortKey& particleKey )
        {
            const int32 layerOrder = batchKey.compareLayer( particleKey );
            return layerOrder != 0 ? layerOrder < 0 : batchKey._depth >= particleKey._depth;
        }

    private:
        /**
         * @brief 주 뷰 투명 정렬의 작업 배열입니다.
         * @details 비교 함수가 원소마다 raw 에서 바운드를 읽어 거리를 다시 구하면 투명 2000개에 비교 22000번,
         *          무작위 읽기 44000번이 발생합니다. 그 raw 는 다른 코어가 방금 쓴 것이라 원격 캐시에서 가져옵니다. 키를 한 번 계산해 두면 읽기는 2000번이고, 정렬은 12바이트 연속 배열 위에서 돕니다.
         */
        vector<GPUTransparentSortKey> _listKey;
        /// @brief 추가 뷰 정렬의 임시 배열입니다. 뷰마다 다시 씁니다.
        vector<GPUTransparentSortKey> _listViewKey;
        /// @brief 추가 뷰의 배치 순서마다 가장 먼저 그리는 인스턴스의 키입니다(입자 자리 정하기). 뷰마다 다시 씁니다.
        vector<GPUTransparentSortKey> _listViewBatchHeadKey;
        /// @brief 추가 뷰의 배치마다 가장 먼저 그릴 인스턴스의 순번입니다(`updateViewOrder`). 뷰마다 다시 씁니다.
        vector<uint32> _listViewBatchFirstRank;
        /// @brief 추가 뷰의 꼬리 순번 배열(`GPUViewTransparentOrder::_pListRank`)의 풀입니다. 스냅샷이 놓은 배열만 다시 쓴다.
        SharedVectorPool<uint32> _rankPool;
        /** @brief 투명 정렬의 깊이 축입니다. 영벡터면 카메라까지의 거리를 씁니다. */
        float3 _axis{};
    };
} // namespace sw

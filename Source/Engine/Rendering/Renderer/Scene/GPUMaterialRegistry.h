/**
 * @file GPUMaterialRegistry.h
 * @brief 머티리얼 그룹(셰이더 타입), 머티리얼 원소의 영속 인덱스, 셰이더 퍼뮤테이션 테이블을 관리합니다(언리얼 GPUScene 의 영속 ID 에 해당).
 * @details `GPUSceneBuilder` 가 값 멤버로 두고 직접 부릅니다(가상 호출 없음). 렌더 스레드가 읽는 것(그룹의 경로와 원소, 퍼뮤테이션 목록)은
 *          스냅샷(`GPUSceneSnapshot::getMaterialGroups`, `_pListShaderPermutation`)에 두고, 찾는 맵, 회수 시계, 프리리스트는 여기에 둡니다.
 *          스냅샷은 빌더가 가지고 매 프레임 복사해 내보내므로 함수마다 인자로 받습니다(포인터로 붙들면 빌더를 옮길 때 끊어집니다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IDAllocator.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderVersion.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw
{
    class Material;
    class MaterialInstance;
    struct MaterialPSOWarmEntry;

    /**
     * @class GPUMaterialRegistry
     * @brief 머티리얼 원소 레지스트리입니다. 게임 스레드 전용이며 GPU 를 알지 못합니다.
     */
    class SW_API GPUMaterialRegistry
    {
    public:
        /**
         * @brief (머티리얼, 인스턴스)의 퍼뮤테이션 해시를 반환합니다. 셰이더 경로와 정적 define 을 함께 봅니다.
         * @details 인스턴스는 키워드를 덮어쓸 수 있으므로 인스턴스가 있으면 그 해시를 씁니다(부모의 해시를 이미 포함합니다).
         *          @p bAppearanceDither 면 등장 디더 변형(`kAppearanceDitherDefine`)의 해시입니다 — 등장 중인 인스턴스만 그 변형으로 따로 배치됩니다.
         */
        static uint64 computePermutationHashFor( const Material* pMaterial, const MaterialInstance* pInstance, bool bAppearanceDither );
        /** @brief 게임 스레드가 고정 머티리얼에서 읽어 둔 값(`MaterialPSOWarmEntry`)으로 같은 퍼뮤테이션을 만듭니다(렌더 스레드의 PSO 미리 만들기). */
        static GPUShaderPermutation makeShaderPermutation( const MaterialPSOWarmEntry& entry, bool bAppearanceDither );

        /**
         * @brief 그룹 목록, 원소 테이블, 퍼뮤테이션 테이블을 통째로 비웁니다. 그룹 기준이 바뀌었을 때 부릅니다.
         * @details 그룹 목록(스냅샷)과 버퍼 열쇠에서 인덱스를 찾는 맵은 한 몸이라 함께 비웁니다. 회수 시계(빌드 번호)는 그대로 둡니다.
         */
        void reset( GPUSceneSnapshot& inoutSnapshot );
        /** @brief 머티리얼의 (셰이더 경로, 원소 stride) 그룹 인덱스를 찾거나 만듭니다(배치를 방출할 때 부릅니다). 머티리얼이 없으면 kInvalidMaterialGroup 입니다. */
        uint32 getOrCreateMaterialGroup( const Material* pMaterial, GPUSceneSnapshot& inoutSnapshot );
        /** @brief 퍼뮤테이션 인덱스를 찾거나 만듭니다(배치를 방출할 때 부릅니다). 머티리얼이 없으면 kInvalidShaderPermutation 입니다. */
        uint32 getOrCreateShaderPermutation( const Material* pMaterial, const MaterialInstance* pInstance, bool bAppearanceDither, GPUSceneSnapshot& inoutSnapshot );
        /**
         * @brief 전체 재구축을 시작합니다. 빌드 번호를 증가시키고 그룹마다의 직전 조회 결과를 버립니다.
         * @details 원소 인덱스는 지우지 않습니다. 처음 본 쌍에만 슬롯을 주고 쓰이지 않으면 `freeUnusedMaterialElements` 가 지연 회수합니다.
         */
        void beginBuild();
        /**
         * @brief (머티리얼, 인스턴스) 쌍을 그룹에 넣고 원소 인덱스(materialIndex)를 반환합니다(배치를 방출할 때 인스턴스마다 부릅니다).
         * @details 같은 쌍은 같은 원소를 공유합니다. 배치를 합치면 한 배치 안에 원소가 여러 개 들어갑니다. 이번 빌드 번호로 스탬프를 찍습니다.
         *          머티리얼이 없거나 그룹이 없으면 오류를 남기고 `kInvalidMaterialElement` 입니다.
         */
        [[nodiscard]] uint32 assignMaterialElement( const shared_ptr<Material>& material, const shared_ptr<MaterialInstance>& instance, uint32 groupIndex,
                                                    GPUSceneSnapshot& inoutSnapshot );
        /**
         * @brief 배치 구성을 그대로 둔 프레임(제자리 갱신)에 회수 시계를 돌립니다. 빌드 번호를 증가시키고 배치가 쓰는 원소에 스탬프를 찍습니다.
         * @details 스탬프는 원소에 찍습니다. 인스턴스를 돌 필요 없이 배치가 기록해 둔 (배치, 원소) 쌍만 돕니다.
         *          listBatchElementRange 는 배치마다 listBatchElementIndex 의 구간입니다.
         */
        void markBatchElements( const vector<GPUMeshBatch>& listBatch, const vector<GPUInstanceDirtyRange>& listBatchElementRange,
                                const vector<uint32>& listBatchElementIndex );
        /** @brief 오래 쓰이지 않은 머티리얼 원소를 회수해 프리리스트로 돌립니다. 인덱스는 옮기지 않습니다. */
        void freeUnusedMaterialElements( GPUSceneSnapshot& inoutSnapshot );
        /**
         * @brief 모든 원소의 (프록시, 사본)을 지금 값으로 맞춥니다. 배치 구성을 그대로 둔 프레임에도 매 빌드 부릅니다(값만 바뀐 머티리얼이 있다).
         * @details 바뀌지 않은 머티리얼은 세대 비교 한 번으로 같은 사본을 돌려준다(`Material::updateRenderBinding`). 렌더 스레드는 사본이 바뀐 원소만 올린다.
         *          원소가 그대로이고 사본을 정하는 입력(`MaterialRenderInputs`)도 지난 맞추기 때와 같으면 통째로 건너뛴다 — 정지한 씬의 비용이 원소 수가 아니라 비교 한 번이다.
         *          입력이 바뀌었으면 렌더 값 변경 기록(`MaterialCache::getRenderValueLog`)에서 바뀐 머티리얼 · 인스턴스만 받아 그 원소와 새 원소만 맞춘다 —
         *          값을 매 프레임 바꾸는 머티리얼의 비용이 장면의 머티리얼 수가 아니라 바뀐 수에 비례한다(유니티 SRP Batcher 의 바뀐 CBUFFER 만 올리기, 언리얼 MID 의 유니폼 무효화).
         *          기록이 넘쳤거나 주인을 모르는 변경(묶음 값) · 셰이더 레이아웃 변경 · 그룹 목록 비움이면 모든 원소를 맞춘다.
         */
        void refreshMaterialBindings( GPUSceneSnapshot& inoutSnapshot );

    private:
        /** @brief 원소 하나의 자리(그룹 번호, 원소 번호)입니다. */
        struct ElementRef
        {
            uint32 _group{ 0 };
            uint32 _index{ 0 };
        };

        /** @brief @p material 의 기본 변형 번호를 찾거나 @p inoutList 끝에 더합니다. @p hash 가 곧 기본 변형이면 `kInvalidShaderPermutation` 입니다. */
        uint32 addBasePermutation( const Material& material, uint64 hash, vector<GPUShaderPermutation>& inoutList );
        /** @brief 원소 하나의 (프록시, 사본)을 지금 값으로 맞춥니다. 사본이 바뀐 원소만 그룹 목록을 고친다(공유 중이면 그때 베낀다). @return 고쳤으면 true. */
        bool refreshElement( GPUSceneSnapshot& inoutSnapshot, const ElementRef& ref, const MaterialRenderInputs& inputs ) const;
        /** @brief 주인 @p pOwner(머티리얼 · 인스턴스) → 원소 목록에서 회수한 원소(기록이 빈 것)를 모두 뺍니다. 남은 것의 순서는 그대로입니다. */
        void unlinkFreedElements( const void* pOwner );
        /**
         * @brief (머티리얼, 인스턴스)의 셰이더 퍼뮤테이션(경로 · define · 해시)을 만듭니다. 머티리얼이 있어야 합니다.
         * @details 배치의 퍼뮤테이션 표(`getOrCreateShaderPermutation`)와 고정한 머티리얼의 PSO 미리 만들기(`FramePSOManager::warmPinnedMaterialPSOs`)가 같은 정의를 쓴다 —
         *          둘이 다르면 미리 만든 PSO 의 키가 실제 배치의 키와 어긋나 다시 만든다.
         */
        static GPUShaderPermutation makeShaderPermutation( const Material& material, const MaterialInstance* pInstance, bool bAppearanceDither );

        /** @brief 원소의 게임 쪽 기록(소유 · 회수 시계)입니다. 스냅샷(패킷)에는 싣지 않는다 — 렌더 스레드가 Material 을 보지 않게. 회수하면 비운다. */
        struct ElementRecord
        {
            shared_ptr<Material>         _material;
            shared_ptr<MaterialInstance> _instance;
            uint64                       _lastUsedBuild{ 0 }; ///< 마지막으로 쓰인 빌드 번호(오래 쓰이지 않은 원소를 회수하는 기준)
        };
        /**
         * @brief 머티리얼 그룹의 원소 인덱스 테이블입니다. `GPUSceneSnapshot::getMaterialGroups` 과 같은 인덱스로 나란히 둡니다.
         * @details 스냅샷의 그룹에는 RT 가 읽는 것(경로, 원소)만 남기고 테이블은 여기 둡니다. 프레임마다 패킷으로 복사되지 않습니다.
         */
        struct MaterialGroupState
        {
            unordered_map<GPUMaterialElementKey, uint32> _mapEntryToIndex;
            /// @brief 원소별 게임 쪽 기록입니다(스냅샷 그룹의 `_listEntry` 와 같은 인덱스).
            vector<ElementRecord> _listEntryRecord;
            /// @brief 회수된 원소 슬롯입니다. 인덱스를 옮기지 않고 재사용합니다. 옮기면 영속 ID 가 아니게 됩니다.
            IDAllocator<uint32, IDPolicy::Reuse> _freeEntry;
            /// @brief 직전 조회 결과입니다. 배치 안의 인스턴스는 정렬되어 있어 대부분 같은 원소를 연속으로 조회합니다.
            GPUMaterialElementKey _lastKey{};
            uint32                _lastIndex{ 0 };
            uint8                 _bHasLast{ SW_FALSE };
        };

    private:
        /// @brief 그룹 버퍼 열쇠(`GPUMaterialGroup::_bufferKey`)에서 `GPUSceneSnapshot::getMaterialGroups` 인덱스를 찾는 맵입니다. 배치마다 그룹 목록을 훑지 않기 위한 것입니다.
        unordered_map<uint64, uint32> _mapBufferKeyToGroup;
        vector<MaterialGroupState>    _listMaterialGroupState;
        /// @brief 퍼뮤테이션 해시에서 `GPUSceneSnapshot::_pListShaderPermutation` 의 인덱스를 찾는 맵입니다.
        unordered_map<uint64, uint32> _mapPermutationToIndex;
        /// @brief 빌드 번호입니다. 원소가 마지막으로 쓰인 시점을 측정하는 데만 씁니다(회수 판정).
        uint64 _buildCounter{ 0 };
        /// @brief 마지막 `refreshMaterialBindings` 가 맞추기 전에 읽은 입력입니다. 같고 원소가 그대로면 다시 맞추지 않는다.
        MaterialRenderInputs _lastRefreshInputs{};
        /// @brief 그룹 목록을 비웠다(`reset`) — 다음 맞추기는 모든 원소를 본다.
        uint8 _bAllElementsStale{ SW_TRUE };
        /// @brief 지난 맞추기 뒤 생긴 원소입니다(사본이 비었다). 입력이 같아도 이것들은 맞춘다.
        vector<ElementRef> _listNewElement;
        /// @brief 머티리얼 · 인스턴스 주소 → 그 주인을 키에 가진 원소들입니다(머티리얼이면 그 인스턴스의 원소도 — 인스턴스 사본은 부모 바이트 위에 덮어쓴다). 렌더 값 변경 기록의 주인을 원소로 바꾼다.
        unordered_map<const void*, vector<ElementRef>> _mapOwnerToElement;
        /// @brief 맞추기가 변경 기록에서 꺼낸 주인입니다(작업 배열).
        vector<const void*> _listChangedOwnerScratch;
        /// @brief 이번 회수에서 원소를 잃은 주인입니다(작업 집합 — `freeUnusedMaterialElements` 마다 비운다).
        unordered_set<const void*> _uniqueFreedOwnerScratch;
        /// @brief 전체 맞추기가 리플렉션을 한꺼번에 구하려고 모으는 머티리얼입니다(작업 배열 — 호출마다 비운다).
        vector<Material*> _listMaterialScratch;
    };
} // namespace sw

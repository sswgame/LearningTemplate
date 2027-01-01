/**
 * @file PrimitiveRegistry.h
 * @brief 그릴 수 있는 컴포넌트의 레지스트리입니다.
 *
 * [왜 별도 클래스인가]
 * 렌더러가 매 프레임 씬을 뒤져 그릴 것을 찾는 대신, 그릴 것이 붙을 때 자기를 등록합니다.
 * 그러면 프레임 루프에서 타입 검사(`TypeCastUtil::castTo`)가 사라지고, 비용이 "전체 컴포넌트 수"가 아니라
 * "그릴 것의 수"에 비례합니다.
 *
 * 이것을 GameObjectManager 안에 두지 않은 이유는 `TickRegistry` 와 같습니다. 매니저는 이미 오브젝트
 * 저장소, 컴포넌트 풀, 팩토리, 틱 레지스트리를 가지고 있어서, 여기에 레지스트리까지 넣으면 컴포넌트가
 * 등록 하나 하려고 그 모두에 손이 닿습니다. 기능을 별도 타입으로 떼어 두면 컴포넌트는 자기가 쓰는
 * 것만 가지고 있으면 됩니다. 언리얼이 `UWorld` 안에 `FScene` 과 `FPhysScene` 을 따로 두는 것과 같은
 * 구성입니다.
 *
 * 레지스트리는 기반 타입(`PrimitiveComponent`, `PrimitiveBatch`)의 멤버만 부릅니다. 메시 헤더를 include 하지 않으므로 코어가 기능 폴더를
 * 가리키지 않습니다. 들어오는 타입이 메시 계열뿐이라는 불변식은 기반의 private 생성자가 지킵니다(`PrimitiveComponent.h`).
 * 메시 칸과 배치 항목은 실제 형식(`MeshComponent*` · `MeshInstanceBatch*`, 앞 선언)으로 들고 내줍니다. 읽는 쪽(빌더 · 복셀 · 스트리밍)이 칸마다
 * `static_cast` 하지 않습니다(언리얼 `FScene` 이 프리미티브를 형식 있는 목록으로 주는 자리). 기반으로 올리는 변환은 메시 형식을 아는 등록 쪽이 합니다(`TypedSlot`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Rendering/Graphics/Core/SpanAllocator.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Component;
    class MeshComponent;
    class MeshInstanceBatch;
    class PrimitiveComponent;
    class PrimitiveBatch;

    /**
     * @brief 인스턴스 배치의 항목 하나입니다. 레지스트리의 프리미티브 번호 공간에서 메시 칸 영역 뒤에 이어 붙습니다. 빈 칸(지운 배치의 자리)은 `_pBatch` 가 널입니다.
     * @details 번호는 메시 칸 영역의 크기(`getAll().size()` — 빈 칸 포함), 배치의 첫 항목 위치, 항목 인덱스를 더한 값이다. 메시 칸 영역은 두 배씩만 늘고
     *          그때만 이 번호가 밀린다 — 그 변경은 배치 세대(`getLayoutGeneration`)를 올려 빌더가 전체 수집으로 간다.
     */
    struct PrimitiveInstanceEntry
    {
        MeshInstanceBatch* _pBatch{ nullptr };
        uint32             _index{ 0 };
        /// @brief 이 칸에 들어온 차례입니다(`PrimitiveRegistry::getPrimitiveSerials` 와 같은 뜻 — 칸을 다시 쓸 때마다 오른다). 지운 뒤에도 남겨 다음 차례가 이어진다.
        uint32 _serial{ 0 };
    };

    /**
     * @class PrimitiveRegistry
     * @brief 등록된 프리미티브 목록과 "무엇이 바뀌었나" 신호를 관리합니다.
     * @note 락 순서에 주의하십시오. 이 클래스의 락은 항상 가장 안쪽입니다. 매니저나 계층이 자기 락을 쥔 채
     *       등록과 해제를 부를 수 있으므로, 반대로 이 락을 쥔 채 매니저 락을 잡으면 교착이 됩니다. 그래서 등록과 해제는
     *       여기서만 끝냅니다(더티 표시는 락을 쓰지 않습니다).
     */
    REFLECT( DevReflect )
    class SW_API PrimitiveRegistry
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief 에셋 로드(또는 그 뒤의 등장 · 조립)를 기다리는 컴포넌트가 프레임마다 받는 함수입니다. 아직 기다리면 true, 다 끝났으면 false 를 반환합니다.
         * @details 씬 컴포넌트에 묶지 않는다 — 메시를 직접 그리지 않고 읽은 에셋으로 다른 컴포넌트를 조립하는 컴포넌트(외형)도 같은 목록에 걸어야
         *          자동화의 "에셋 일 0" 이 그 조립까지 센다(따로 세는 길을 두지 않는다).
         * @param deltaTime 이번 씬 프레임의 시간입니다 — 등장 비율을 올리고 내리는 데 쓴다(`MeshComponent::beginFadeIn`).
         */
        using AssetWaitFunction = bool ( * )( Component& component, GameSeconds deltaTime );
        /**
         * @brief 등록 함수가 받는 메시 계열 객체 하나입니다. 같은 객체를 실제 형식과 기반 형식 두 포인터로 듭니다.
         * @details 이 헤더는 메시 헤더를 include 하지 않아 두 형식 사이를 변환하지 못한다. 메시 형식을 아는 부르는 쪽 TU 가 포인터 하나로 만든다(`add( this )`).
         *          메시 계열이 아닌 포인터(기반 `PrimitiveComponent*` · `PrimitiveBatch*` 포함)는 컴파일되지 않는다.
         */
        template <class TMesh, class TBase>
        struct TypedSlot
        {
            TMesh* _pMesh;
            TBase* _pBase;

            template <class TObject>
            TypedSlot( TObject* pObject ) // NOLINT(misc-explicit-constructor): 등록 함수가 메시 포인터를 그대로 받는다
                : _pMesh{ pObject }
                , _pBase{ pObject }
            {
            }
        };
        /** @brief 메시 컴포넌트 칸입니다(`add` · `remove` · `markDirty`). */
        using MeshSlot = TypedSlot<MeshComponent, PrimitiveComponent>;
        /**
         * @brief 인스턴스 배치입니다(`addInstanceBatch`). 항목(`PrimitiveInstanceEntry::_pBatch`)이 가리킬 실제 형식은 등록 때 받은 이 값에서 온다.
         * @details 해제 · 더티 표시는 기반 소멸자(메시 헤더를 모르는 TU)가 부르므로 기반 포인터를 받는다.
         */
        using BatchSlot = TypedSlot<MeshInstanceBatch, PrimitiveBatch>;
        /** @brief 빈 레지스트리를 만듭니다. */
        PrimitiveRegistry() = default;
        /**
         * @brief 레지스트리를 비웁니다. 프리미티브의 수명은 GameObject 가 관리합니다.
         * @details 아직 등록된 인스턴스 배치가 있으면 그 배치의 레지스트리 포인터를 비웁니다. 배치가 나중에 사라져도 여기로 오지 않게 합니다.
         */
        ~PrimitiveRegistry();

        PrimitiveRegistry( const PrimitiveRegistry& )            = delete;
        PrimitiveRegistry& operator=( const PrimitiveRegistry& ) = delete;

        /** @brief 프리미티브를 등록합니다. 붙을 때 한 번 부릅니다. 이미 등록됐으면 무시합니다. */
        void add( MeshSlot mesh );
        /** @brief 프리미티브를 등록 해제합니다. 여러 번 불러도 안전합니다. */
        void remove( MeshSlot mesh );

        /**
         * @brief 이 프리미티브의 렌더 상태가 바뀌었다고 표시합니다. 잠금이 없습니다. 워커 스레드에서 불러도 됩니다.
         * @details 트랜스폼 플러시가 루트 서브트리마다 병렬로 돌면서 이 함수를 부른다. 뮤텍스를 쥐고 목록에 push 하면 큐브 8000 개가
         *          모두 움직이는 프레임에 워커들이 그 잠금을 8000 번 다투므로, 슬롯마다 원자 비트 하나를 쓴다(워드 하나가 슬롯 64 개이며
         *          `_arrDirtyWord` 가 그 워드다). 0 에서 1 로 바꾼 쪽만 "하나라도" 플래그를 켠다. 컴포넌트 쪽에는 더티 표시가 없다(비트필드라 워커의 쓰기가
         *          이웃 비트와 같은 바이트를 고친다). 이 플래그가
         *          유일한 기준이고, 이미 켜진 슬롯은 읽기만 하므로 같은 프리미티브를 여러 번 표시해도 쓰기는 한 번이다.
         *          `_listPrimitive` 는 잠금 없이 읽는다. add 와 remove 는 게임 스레드가 병렬 구간 밖에서만 부른다
         *          (컴포넌트 추가와 제거는 틱 중에 미뤄진다). 그 전제가 깨지면 컨테이너 레이스 탐지기가 잡는다.
         */
        void markDirty( MeshSlot mesh );
        /**
         * @brief 프리미티브 번호 하나의 월드 행렬만 바뀌었다고 표시합니다. 잠금이 없습니다. 워커에서 불러도 됩니다.
         * @details 트랜스폼 슬롯에 적힌 번호로 표시한다(`SceneTransformPage::_arrPrimitiveIndex`). 틱 뒤 적용이 컴포넌트를 거치지 않고 부르는
         *          곳이라 `markDirty` 처럼 목록과 대조하지 않는다. 번호는 이 레지스트리가 준 것이고, add 와 remove 는 병렬 구간 밖이기 때문이다.
         *
         *          렌더 상태(`markDirty`)와 플래그가 따로다. 빌더는 이쪽만 켜진 프리미티브를 다시 모으지 않고 트랜스폼 저장소의 행렬만
         *          옮긴다(언리얼이 `UpdatePrimitiveTransform` 을 프록시 재생성과 구분하는 것과 같다). 메시, 머티리얼, 가시성은 움직였다고
         *          바뀌지 않기 때문이다.
         */
        void markTransformDirty( uint32 primitiveIndex );
        /**
         * @brief 프리미티브 집합이 바뀌었음을 표시합니다(등록 · 해제가 스스로 부르고, 정적 여부를 바꾼 메시도 부른다). 오브젝트 활성 토글은 여기가 아니라
         *        그 오브젝트의 메시가 자기 슬롯을 더티로 표시합니다(`Component::onOwnerActiveInHierarchyChanged`).
         * @details 집합 전체를 보는 소비자(실시간 프로브의 복셀 격자)가 이 세대로 캐시를 버린다. 칸 번호는 바뀌지 않으므로 GPUScene 은
         *          이 세대로 전체 수집을 하지 않는다 — 바뀐 칸은 더티 비트로 받는다(`getLayoutGeneration`).
         */
        void markSetDirty() { _setGeneration.fetch_add( 1, std::memory_order_relaxed ); }

        /**
         * @brief 메시 칸 영역입니다. 렌더 스냅샷 수집의 입력입니다(인스턴스 배치 항목은 `getInstanceEntries`). 빈 칸은 널입니다.
         * @details 칸은 고정이다 — 지우면 그 칸을 비워 프리리스트에 넣고 다음 등록이 다시 쓴다(언리얼 `FScene` 의 영속 프리미티브 칸 · 유니티 GPU Resident Drawer 의 인스턴스 칸).
         *          그래서 하나를 더하거나 지워도 다른 프리미티브의 번호가 그대로이고, GPUScene 은 바뀐 칸만 다시 모은다.
         */
        const vector<MeshComponent*>& getAll() const { return _listPrimitive; }
        /** @brief 집합의 세대입니다. 등록 · 해제 · 정적 여부 바꾸기에 오릅니다(`markSetDirty`). */
        uint64 getSetGeneration() const { return _setGeneration.load( std::memory_order_relaxed ); }
        /**
         * @brief 칸 배치의 세대입니다. 칸 번호가 밀릴 때(메시 칸 영역을 늘려 인스턴스 항목 번호가 밀림)만 오릅니다. 값이 달라졌으면 칸마다의 캐시를 버리고 전체를 다시 모읍니다.
         * @details 늘리기는 두 배씩이라 드물다. 그 밖의 등록 · 해제는 칸을 옮기지 않고 그 칸만 더티로 표시한다.
         */
        uint64 getLayoutGeneration() const { return _layoutGeneration.load( std::memory_order_relaxed ); }
        /**
         * @brief 메시 칸의 변경 세대입니다. 메시 칸이 등록 · 해제됐거나 움직였거나 렌더 상태가 바뀐(`consumeDirty`) 때 오릅니다 — 값이 같으면 그 사이 아무것도 바뀌지 않았다.
         * @details 더티 비트는 GPUScene 빌더가 가져가며 지운다. 이 세대는 그 뒤에도 남아 다른 소비자(실시간 프로브의 복셀 격자)가 제 세대 뒤에 바뀐 칸만 다시 본다.
         *          인스턴스 배치 · 정적 여부 바꾸기는 집합 세대만 올린다 — 메시 칸이 아니다.
         */
        uint64 getMeshChangeGeneration() const { return _meshChangeGeneration; }
        /**
         * @brief 변경 세대 @p sinceGeneration 뒤에 등록 · 해제됐거나 움직였거나 렌더 상태가 바뀐 메시 칸을 @p outListSlot 에 담습니다(오름차순, 겹침 없음). 게임 스레드에서 부릅니다.
         * @details 칸마다 마지막 변경 세대를 들어 오래 안 본 소비자도 거슬러 간다. 다른 레지스트리의 세대(에디터 월드 ↔ PIE)면 false 이고, 부르는 쪽은 다시 만든다.
         * @param bIncludePending 더티 표시가 서 있고 아직 `consumeDirty` 가 가져가지 않은 칸도 담습니다(표시는 그대로, 병렬 구간 밖에서만). 빌더는 씬 갱신 뒤에 더티를
         *                        가져가므로, 갱신 안에서 사본을 맞추는 쪽(`MeshLODSubsystem`)은 이것 없이는 이번 프레임의 변경을 못 본다.
         */
        [[nodiscard]] bool collectMeshChanges( uint64 sinceGeneration, vector<uint32>& outListSlot, bool bIncludePending = false ) const;
        /**
         * @brief `collectMeshChanges` 에서 움직이기만 한 칸을 뺀 것입니다(등록 · 해제 · 렌더 상태 · 머티리얼 도착). `consumeDirty` 가 아직 가져가지 않은 칸도 담습니다.
         * @details 컴포넌트 · 메시에서 읽은 값을 든 쪽(`MeshLODSubsystem`)이 쓴다. 움직인 칸의 월드 값은 사본을 두지 않고 트랜스폼 저장소(`getTransformSlots`)에서 읽는다.
         */
        [[nodiscard]] bool collectMeshStateChanges( uint64 sinceGeneration, vector<uint32>& outListSlot ) const;
        /**
         * @brief 메시 칸 @p listSlot 에 새 변경 세대를 찍습니다(빈 목록이면 아무 일도 없다). 더티 비트는 세우지 않습니다.
         * @details 프리미티브는 그대로인데 그것이 쓰는 머티리얼이 늦게 준비된 칸이다 — 머티리얼 초기화는 프리미티브에 신호를 남기지 않는다. GPUScene 빌더가 그 칸을 스스로 다시 보고 여기에 알린다.
         */
        void markMeshChanged( const vector<uint32>& listSlot );
        /** @brief 렌더 상태가 바뀐 프리미티브가 하나라도 있으면 true 입니다. */
        bool hasDirty() const;
        /**
         * @brief 더티 목록을 둘로 나눠 옮기고 표시를 지웁니다(목록 가져오기와 표시 지우기를 합친 동작입니다). 렌더 상태가 바뀐 번호는 `outListStateSlot` 에,
         *        월드 행렬만 바뀐 번호는 `outListTransformSlot` 에 담습니다. 둘 다 오름차순이고 겹치는 번호는 없습니다(둘 다 켜진 번호는 앞쪽에 담습니다).
         * @details 받는 쪽은 바뀐 것만 다시 모으려고 이 목록을 쓴다(8000 개 중 10 개만 움직이면 10 개만 모은다).
         */
        void consumeDirty( vector<uint32>& outListStateSlot, vector<uint32>& outListTransformSlot );
        /**
         * @brief 메시 컴포넌트마다 트랜스폼 저장소의 슬롯 번호입니다(`getAll()` 과 같은 순서와 길이). 빌더가 행렬을 컴포넌트를 거치지 않고 읽습니다.
         * @details 슬롯 번호는 컴포넌트 수명 동안 바뀌지 않으므로 등록할 때 한 번 기록하고, 제거할 때 위치 이동을 따라간다.
         */
        const vector<uint32>& getTransformSlots() const { return _listPrimitiveTransformSlot; }
        /**
         * @brief 메시 칸마다 그 칸에 들어온 차례입니다(`getAll()` 과 같은 길이). 등록이 칸을 받을 때마다 오른다(지운 칸을 다시 쓰면 다른 값).
         * @details 칸 번호에 묶인 GPU 상태(인스턴스 LOD 전환 · 칸 순 인스턴스 버퍼)가 칸을 다시 쓴 것을 알아채는 근거다 — 같은 칸 · 같은 내용이어도 차례가 다르면 다른 물체다.
         *          인스턴스 항목 칸의 차례는 `PrimitiveInstanceEntry::_serial` 이다.
         */
        const vector<uint32>& getPrimitiveSerials() const { return _listPrimitiveSerial; }

        /**
         * @brief 인스턴스 배치를 등록합니다. 항목마다 프리미티브 번호 하나를 받습니다(메시 컴포넌트 뒤에 이어서). 집합 세대가 오릅니다.
         * @details 배치는 소유하지 않는다. 배치가 먼저 사라지면 자기 소멸자에서 빠지고, 레지스트리가 먼저 사라지면 배치의 포인터를 비운다.
         */
        void addInstanceBatch( BatchSlot batch );
        /** @brief 인스턴스 배치를 제거합니다. 항목 구간을 비워 프리리스트에 돌려줍니다(다른 배치는 자리가 그대로다). 집합 세대가 오릅니다. `removeInstanceBatches` 의 배치 하나짜리 호출입니다. */
        void removeInstanceBatch( PrimitiveBatch* pBatch );
        /**
         * @brief 인스턴스 배치 여럿을 한 번에 제거합니다. 배치마다 항목 구간을 비우고 더티로 표시한 뒤 빈 구간 목록에 합칩니다(집합 세대는 한 번 오릅니다).
         * @details 남은 배치는 옮기지 않는다 — 옮기면 그 뒤 항목 전부의 칸 번호가 바뀌어 GPUScene 이 전체를 다시 모은다. 이 레지스트리에 들지 않은 배치 · 널 · 두 번 넘긴 배치는
         *          건너뜁니다. 지운 배치는 등록 전 상태가 됩니다.
         */
        void removeInstanceBatches( vector_reference<PrimitiveBatch* const> listBatch );
        /** @brief 배치의 항목 하나를 더티로 표시합니다. 그 항목의 프리미티브 번호에 플래그를 켭니다. */
        void markInstanceDirty( PrimitiveBatch* pBatch, uint32 index );
        /** @brief 인스턴스 배치의 항목 목록입니다. 메시 칸 영역 뒤에 이어지는 프리미티브들이고, 빈 항목(`_pBatch` 널)은 지운 배치의 자리입니다. */
        const vector<PrimitiveInstanceEntry>& getInstanceEntries() const { return _listInstanceEntry; }
        /** @brief 살아 있는 칸 수입니다(등록된 메시 + 등록된 배치의 항목 — 빈 칸은 세지 않는다). 디버그 HUD 가 읽습니다. */
        uint32 getLiveSlotCount() const;
        /**
         * @brief 에셋 로드(`AssetHandle`)를 기다리는 컴포넌트를 겁니다(게임 스레드). 이미 걸려 있으면 함수만 바꿉니다.
         * @details 기반에 가상 함수를 더하지 않으려고 함수 포인터로 받는다(파일 머리 `PrimitiveComponent.h`). 프리미티브는 `remove` 가 같이 빼고,
         *          이 레지스트리에 인스턴스 배치를 거는 컴포넌트(폴리지 · VFX. 메시가 와야 배치를 짓는다)는 등록을 풀 때 `removeAssetWaiter` 로 뺀다. 사라진 컴포넌트는 불리지 않는다.
         *          자동화의 "에셋 일 0" 판정(`CaptureReadiness::countPendingSceneJobs`)이 이 목록의 수를 센다 — 메시를 기다리는 컴포넌트는 여기에 걸어야 사진이 기다린다.
         */
        void addAssetWaiter( Component* pComponent, AssetWaitFunction pFunction );
        /** @brief 기다리는 컴포넌트를 뺍니다(등록을 풀 때). 걸려 있지 않으면 아무 일도 없습니다. */
        void removeAssetWaiter( const Component* pComponent );
        /**
         * @brief 기다리는 프리미티브의 함수를 한 번씩 부르고 다 받은 것을 뺍니다(씬 프레임 `AssetArrival` 단계, 게임 스레드, 병렬 구간 밖).
         * @details 함수 안에서 다시 `addAssetWaiter` 를 불러도 된다(다른 메시로 바꿔 다시 기다리는 경우) — 반환값이 남길지를 정한다.
         */
        void updateAssetWaiters( GameSeconds deltaTime );
        /**
         * @brief 대기자를 한 번 돌며 시간에 묶인 대기(메시 등장 · 사라지기 디더)를 한 걸음에 끝냅니다. 로드 · 조립처럼 시간이 아닌 일을 기다리는 대기자는 남는다.
         * @details 게임 시간을 흘리지 않고 그림을 찍는 쪽(초상화 스튜디오, 렌더 정착 동안 게임 시간을 멈추는 자동화)이 부른다. 경과 0 인 도착 단계로는 등장이 끝나지 않아
         *          "에셋 일 0" 이 오지 않는다. 언리얼이 카메라 컷에서 거리 페이드 전환을 끄는(`bDisableDistanceBasedFadeTransitions`) 자리다.
         */
        void finishTimedAssetWaits() { updateAssetWaiters( GameSeconds{ kFinishTimedWaitSeconds } ); }
        /** @brief `finishTimedAssetWaits` 가 넘기는 경과(초)입니다. 어느 등장 시간(`MeshComponent::_appear`)보다 길다. */
        static constexpr float32 kFinishTimedWaitSeconds = 1.0e6f;
        /** @brief 에셋을 기다리는 컴포넌트 수입니다(테스트 · 진단 · 자동화의 캡처 대기). */
        size_t countAssetWaiters() const { return _listAssetWaiter.size(); }

        /**
         * @brief LOD 단계가 여럿인 메시를 그리는 프리미티브를 겁니다(게임 스레드). 이미 걸려 있으면 무시합니다. 메시 LOD 고르기(`MeshLODSubsystem`)가 이 목록만 돈다.
         * @details 씬의 모든 프리미티브를 프레임마다 훑지 않으려고 따로 둔다. 메시가 바뀔 때 컴포넌트가 걸고 떼며, `remove` 가 같이 뺀다.
         */
        void addLODPrimitive( MeshComponent* pMesh );
        /** @brief LOD 목록에서 뺍니다. 걸려 있지 않으면 아무 일도 없습니다. */
        void removeLODPrimitive( MeshComponent* pMesh );
        /** @brief LOD 단계가 여럿인 메시를 그리는 프리미티브들입니다(게임 스레드). 번호로 나눠 읽을 수 있고, 빼면 끝 원소가 그 자리로 옵니다. */
        const vector<MeshComponent*>& getLODPrimitives() const { return _listLODPrimitive; }

    private:
        /** @brief 프리미티브 번호 공간의 크기입니다(메시 칸 영역 + 인스턴스 항목 목록, 빈 칸 포함). */
        FUNCTION( TestCallable )
        uint32 getSlotCount() const { return static_cast<uint32>( _listPrimitive.size() + _listInstanceEntry.size() ); }

    private:
        /** @brief 에셋을 기다리는 컴포넌트 하나입니다. */
        struct AssetWaiter
        {
            Component*        _pComponent{ nullptr };
            AssetWaitFunction _pFunction{ nullptr };
        };

        /** @brief `_mutex` 를 이미 쥔 채로 LOD 목록에서 뺍니다. */
        void removeLODPrimitiveLocked( const MeshComponent* pMesh ) SW_REQUIRES_LOCK( _mutex );
        /** @brief `_mutex` 를 이미 쥔 채로 기다리는 컴포넌트를 뺍니다. */
        void removeAssetWaiterLocked( const Component* pComponent ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 대기자 자리를 끝 자리로 메우고 옮겨 온 대기자의 번호를 고칩니다. 부르는 쪽이 이 자리의 번호 칸을 먼저 지운다. */
        void removeAssetWaiterSlotLocked( size_t waiterIndex ) SW_REQUIRES_LOCK( _mutex );

        /** @brief 메시 칸 영역의 처음 크기입니다(그 뒤로 두 배씩). 더티 비트 워드 하나(64 칸)와 같다. */
        static constexpr uint32 kInitialMeshSlotCount = 64;
        /** @brief 메시 칸 하나의 등록 · 해제를 그 칸의 변경 세대에 적고 집합 세대를 올립니다(`_mutex` 를 쥔 채). */
        void recordMeshSetChange( uint32 slot ) SW_REQUIRES_LOCK( _mutex );

        /**
         * @brief 메시 칸 영역을 두 배로 늘리고 새 칸을 프리리스트에 넣습니다(`_mutex` 를 쥔 채). 인스턴스 항목 번호가 밀리므로 배치 세대를 올리고 더티 비트를 버립니다.
         * @details 비트를 버려도 잃는 것이 없다 — 배치 세대가 오르면 빌더가 모든 칸을 다시 모은다.
         */
        void growMeshRegion() SW_REQUIRES_LOCK( _mutex );
        /** @brief 항목 @p count 개짜리 구간을 `_entrySpan` 에서 떼어 주고, 맞는 빈 구간이 없으면 목록 끝을 늘립니다. 첫 자리를 반환합니다(`_mutex` 를 쥔 채). */
        [[nodiscard]] uint32 allocateEntrySpan( uint32 count ) SW_REQUIRES_LOCK( _mutex );

        /** @brief `_mutex` 를 이미 쥔 채로 더티 표시를 지웁니다. */
        void clearDirtyLocked() SW_REQUIRES_LOCK( _mutex );

        /** @brief 더티 플래그 배열을 최소 @p count 개의 슬롯으로 키웁니다(`_mutex` 를 쥔 채, 병렬 구간 밖). */
        void growDirtyFlags( uint32 count ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 번호 하나에 렌더 상태 플래그를 켭니다. 메시 컴포넌트와 인스턴스 항목이 같은 경로를 씁니다. */
        void markSlotDirty( uint32 slot );
        /** @brief 플래그 배열 @p pArrWord 의 번호 하나를 켭니다. 이미 켜져 있으면 읽기만 합니다. 0 에서 1 로 바꿨으면 "하나라도" 플래그를 켭니다. */
        void markWordBit( atomic<uint64>* pArrWord, uint32 slot );
        /** @brief 플래그 배열 @p pArrWord 의 번호 하나를 내리고, 켜져 있었는지 반환합니다(`_mutex` 를 쥔 채). */
        static bool takeWordBit( atomic<uint64>* pArrWord, uint32 slot );
        /**
         * @brief 이 레지스트리의 세대가 시작할 값입니다 — 레지스트리마다 겹치지 않는 2^32 구간의 첫 값이다.
         * @details 세대를 견주는 캐시(GPUScene 빌더 · 정적 그림자 기록 · 프로브 격자)는 장면이 바뀌어 레지스트리가 새로 생겨도 같은 객체를 붙든다.
         *          세대가 모두 1 에서 시작하면 새 레지스트리의 값이 지난 레지스트리 값과 같아 "그대로" 로 보고 지난 장면의 칸을 남긴다(체인에서 앞 단계 메시가 그려졌다).
         *          언리얼은 월드마다 FScene 과 GPUScene 을 새로 만들어 캐시가 넘어가지 않는다 — 여기서는 세대 값 자체가 레지스트리를 가린다.
         */
        static uint64 issueGenerationBase();
        /** @brief 이번에 가져간 더티 목록(@p listSlot)의 메시 칸에 새 변경 세대를 @p inoutListGeneration 에 찍습니다(`_mutex` 를 쥔 채). 세대는 부르는 쪽이 올렸다. */
        void recordMeshChanges( const vector<uint32>& listSlot, vector<uint64>& inoutListGeneration ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 칸 세대 @p listGeneration 이 @p sinceGeneration 뒤이거나 고른 대기 더티(렌더 상태 · 트랜스폼)가 선 메시 칸을 모읍니다(`collectMeshChanges` · `collectMeshStateChanges` 의 몸통). */
        [[nodiscard]] bool collectChangedSlots( const vector<uint64>& listGeneration, uint64 sinceGeneration, bool bStatePending, bool bTransformPending, vector<uint32>& outListSlot ) const;

    private:
        /** @brief 등록된 메시 컴포넌트입니다. 소유하지 않습니다(수명은 GameObject 가 관리합니다). */
        vector<MeshComponent*> _listPrimitive;
        /** @brief `_listPrimitive` 와 같은 위치의 트랜스폼 슬롯 번호입니다(`getTransformSlots`). 빈 칸은 무효 번호입니다. */
        vector<uint32>                                          _listPrimitiveTransformSlot;
        vector<uint32>                                          _listPrimitiveSerial;                                ///< 메시 칸마다 들어온 차례(`getPrimitiveSerials`)
        vector<uint64>                                          _listMeshChangeGeneration;                           ///< 메시 칸마다 마지막으로 등록 · 해제됐거나 움직였거나 렌더 상태가 바뀐 변경 세대(`collectMeshChanges`). 게임 스레드만 씁니다
        vector<uint64>                                          _listMeshStateChangeGeneration;                      ///< 그 가운데 움직이기만 한 것을 뺀 마지막 변경 세대(`collectMeshStateChanges`)
        uint64                                                  _meshChangeGeneration{ issueGenerationBase() };      ///< `getMeshChangeGeneration`
        uint64                                                  _meshChangeGenerationStart{ _meshChangeGeneration }; ///< 이 레지스트리의 첫 변경 세대 — 이보다 작은 세대는 다른 레지스트리의 것이다
        IDAllocator<uint32, IDPolicy::Reuse> _freePrimitiveSlot SW_GUARDED_BY( _mutex );                             ///< 메시 칸 프리리스트(스택 — 끝에서 꺼낸다). 늘릴 때 작은 번호가 끝에 오게 넣는다
        SpanAllocator _entrySpan                                SW_GUARDED_BY( _mutex );                             ///< 인스턴스 항목 구간 할당기. 용량은 늘 `_listInstanceEntry` 의 크기다
        vector<PrimitiveInstanceEntry>                          _listInstanceEntry;                                  ///< 배치 순서대로 이어 붙은 항목들
        vector<BatchSlot> _listInstanceBatch                    SW_GUARDED_BY( _mutex );                             ///< 등록된 배치(등록 순). 빼기와 자리 당기기에 씁니다
        vector<AssetWaiter>                                     _listAssetWaiter;                                    ///< 에셋 로드를 기다리는 컴포넌트(`addAssetWaiter`). 게임 스레드만 씁니다
        /// @brief 컴포넌트 → `_listAssetWaiter` 자리. 씬을 올리는 동안 걸기 · 풀기가 대기자 수만큼 훑지 않는다.
        unordered_map<const Component*, uint32> _mapAssetWaiterToIndex SW_GUARDED_BY( _mutex );
        vector<MeshComponent*>                                         _listLODPrimitive; ///< LOD 단계가 여럿인 메시의 프리미티브(`addLODPrimitive`). 게임 스레드만 씁니다
        /// @brief 컴포넌트 → `_listLODPrimitive` 자리. 걸기 · 떼기가 O(1) 이라 씬 로드가 O(N^2) 가 되지 않는다.
        unordered_map<const MeshComponent*, uint32> _mapLODPrimitiveToIndex SW_GUARDED_BY( _mutex );
        /**
         * @brief 슬롯마다 "바뀌었다" 비트입니다. 워드 하나가 슬롯 64 개입니다. 원자값이라 워커 여럿이 동시에 표시해도 됩니다.
         * @details `consumeDirty` 는 워드마다 exchange 한 번(8000 슬롯이면 125 번)이고 켜진 비트만 골라 순회한다. 슬롯마다 원자 바이트로 두면
         *          큐브 8000 개가 모두 움직이는 프레임에 잠긴 명령 8000 번이 게임 스레드에서 줄을 서고, 그 줄들은 방금 워커가 쓴 캐시 라인이다.
         *          표시하는 쪽은 그대로 "읽어 보고 없으면 fetch_or" 라 이미 켜진 슬롯은 쓰지 않는다.
         */
        unique_ptr<atomic<uint64>[]> _arrDirtyWord;
        /**
         * @brief 슬롯마다 "월드 행렬만 바뀌었다" 비트입니다(`markTransformDirty`). 구조는 `_arrDirtyWord` 와 같고 같이 늘어납니다.
         * @details 렌더 상태 비트와 따로 두는 이유는 빌더가 이쪽만 켜진 슬롯은 컴포넌트를 다시 읽지 않고 행렬만 옮기기 때문이다. 큐브 8000 개가 모두
         *          움직이면 전부가 이쪽이다.
         */
        unique_ptr<atomic<uint64>[]> _arrTransformDirtyWord;
        /// @brief 더티 비트가 덮는 슬롯 수입니다. 항상 64 의 배수이고 번호 공간(`getSlotCount`) 이상입니다.
        uint32                      _dirtyFlagCapacity{ 0 };
        uint8 _bWalkingAssetWaiters SW_GUARDED_BY( _mutex ){ SW_FALSE }; ///< `updateAssetWaiters` 가 도는 중 — 빼기는 자리를 비우기만 한다
        /**
         * @brief "켜진 플래그가 하나라도 있다"는 표시입니다. `hasDirty` 가 배열을 훑지 않고 답하는 근거입니다.
         * @details 개수가 아니라 플래그로 둔 이유는, 개수를 쓰면 워커 14개가 같은 캐시 라인을 8000 번 fetch_add 해서
         *          병렬 플러시가 직렬(200 us)보다 느려지기 때문이다(262 us). 플래그는 이미 켜져 있으면 읽기만 하므로(쓰기는
         *          프레임에 한 번) 라인이 공유 상태로 유지된다.
         */
        atomic<uint8> _bAnyDirty{ 0 };
        /// @brief add 와 remove(구조 변경)만 보호합니다. 더티 표시는 이 잠금을 쓰지 않습니다.
        mutable mutex         _mutex;
        uint32 _liveSlotCount SW_GUARDED_BY( _mutex ){ 0 }; ///< 살아 있는 칸 수(`getLiveSlotCount`)
        atomic<uint64>        _setGeneration{ issueGenerationBase() };
        atomic<uint64>        _layoutGeneration{ issueGenerationBase() }; ///< 칸 번호가 밀릴 때 오른다(`getLayoutGeneration`)
    };
} // namespace sw

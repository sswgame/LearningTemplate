/**
 * @file MeshCache.h
 * @brief 메시 에셋(`.mesh`)을 경로로 공유하는 캐시와, 그 캐시를 에셋 캐시 레지스트리에 노출하는 함수입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ScopedAssetLoad;
    class IRHIDevice;
    class Mesh;
    struct MeshAssetData;
    enum class MeshCPUAccess : uint8; // 값은 Mesh.h
    struct MeshLoadPolicy;            // 정의는 MeshCache.cpp(표 `AssetLoadTable` 의 정책)
    template <typename TPolicy>
    class AssetLoadTable;

    /**
     * @class MeshLoadOperation
     * @brief `.mesh` 로드 하나의 공유 상태입니다. 로드 단계에서 파일을 읽어 `Mesh` 를 만들고 캐시에 넣습니다. 그리기용 요청(`ReleaseAfterUpload`)이 하나라도 붙은 워커 로드는 넣기 전에 GPU 버퍼까지 만들고, 나머지는 처음 그릴 때 업로드 큐가 만든다.
     */
    class SW_API MeshLoadOperation final : public AssetLoadOperation
    {
    public:
        using AssetType = Mesh;

        MeshLoadOperation( string_view path, MeshCPUAccess cpuAccess );

        /** @brief 읽은 메시입니다. `Ready` 일 때만 값이 있습니다(`AssetHandle::get` 이 상태를 본다). */
        const shared_ptr<Mesh>& getAsset() const { return _pAsset; }

    protected:
        [[nodiscard]] expected<void> runLoad() override;

    private:
        /** @brief 읽은 내용으로 메시를 만듭니다(표에는 넣지 않는다). 구간 · LOD 가 정점과 맞지 않는 깨진 파일이면 nullptr 입니다. */
        [[nodiscard]] shared_ptr<Mesh> createFromData( MeshAssetData&& data, ScopedAssetLoad& loadScope ) const;

    private:
        friend class AssetLoadTable<MeshLoadPolicy>; // 캐시 적중은 읽지 않고 메시를 채워 `Ready` 로 만든다
        friend struct MeshLoadPolicy;                // 읽는 중인 로드에 붙는 `Keep` 요청이 `_cpuAccess` 를 올린다
        shared_ptr<Mesh>      _pAsset;
        atomic<MeshCPUAccess> _cpuAccess;      ///< 읽은 메시의 CPU 정점 — 읽는 동안 온 `Keep` 요청이 올린다(진행 중 표의 잠금 안)
        atomic<bool>          _bDrawRequested; ///< 그리기용 요청이 붙었는가 — `_cpuAccess` 는 `Keep` 이 덮어 그릴 메시인지 말하지 못한다
    };

    /** @brief 메시 로드 핸들입니다. */
    using MeshHandle = AssetHandle<MeshLoadOperation>;

    /**
     * @class MeshCache
     * @brief 메시 에셋을 경로로 공유하고, 에셋 캐시 레지스트리(`AssetManager`)에 등록되어 핫 리로드, 종료, 진단이 다른 캐시와 같은 경로를 탑니다.
     * @details 캐시는 에셋 매니저가 내장 캐시로 만들어 소유하고(정적 창구는 `engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MeshCache>()` 의 상태를 쓴다) 마지막 사용자가 놓은 메시를 유예 프레임 동안 더 쥡니다(`AssetRetention::Lingering`).
     *          그 뒤 `collectUnused` 가 놓고, 디바이스를 떼거나 바꿀 때는 바로 놓아 GPU 자원이 남지 않습니다. 같은 경로는 같은 `Mesh` 이므로
     *          배치 키(메시 포인터)가 갈라지지 않습니다. 씬 로드 워커에서 불러도 됩니다(내부에서 잠급니다).
     */
    REFLECT( DevReflect )
    class SW_API MeshCache final : public AssetCacheBase
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 표(`AssetLoadTable<MeshLoadPolicy>`) · 경고 기록 · 붙은 디바이스입니다(정의는 MeshCache.cpp). */
        struct State;

        /** @brief 빈 캐시를 만듭니다. `AssetManager` 가 내장 캐시로 만든다(`SW_BUILT_IN_ASSET_CACHE`). */
        MeshCache();
        ~MeshCache() override;
        MeshCache( const MeshCache& )            = delete;
        MeshCache& operator=( const MeshCache& ) = delete;

        /** @brief 이 캐시의 상태입니다. 정적 창구와 로드 작업(MeshCache.cpp)만 씁니다. */
        State& getState() { return *_pState; }

        /**
         * @brief 경로의 메시 로드를 요청합니다. 이미 보관 중이면 `Ready` 핸들, 같은 경로를 읽는 중이면 그 로드의 핸들, 아니면 워커에서 새로 읽는 핸들입니다.
         * @details 읽지 못한 경로는 경로마다 한 번만 경고합니다(같은 메시를 쓰는 컴포넌트 수백 개가 같은 줄을 찍지 않게). 실패는 기억하지
         *          않으므로 파일이 생기면 다음 요청이 읽습니다. 준비된 메시는 핸들(또는 그 메시를 받은 쪽)이 쥐는 동안과 그 뒤 유예 프레임 동안 남습니다.
         * @param cpuAccess CPU 정점을 읽을 것이면 `Keep`, 그리기만 하면 `ReleaseAfterUpload` 입니다. 요청이 갈리면 `Keep` 이고, 이미 놓은 메시의 `Keep` 요청은 파일을 다시 읽는 로드다
         */
        static MeshHandle request( string_view path, MeshCPUAccess cpuAccess );
        /**
         * @brief CPU 정점을 읽을 원본(합치기 · 굽기의 재료)이면서 다른 쪽이 그대로 그리기도 하는 메시를 `Keep` 으로 요청합니다. 로드 워커가 GPU 버퍼까지 만든 뒤 캐시에 넣습니다.
         * @details `request( path, Keep )` 만으로 읽으면 버퍼 없는 메시가 캐시에 남아, 뒤에 그리는 쪽의 첫 프레임이 게임 스레드에서 올린다. 아무도 그리지 않는 원본이면 `request` 를 쓴다(버퍼 메모리를 아낀다).
         */
        static MeshHandle requestDrawnSource( string_view path );

        /**
         * @brief 경로의 메시를 공유받습니다. `request` 와 같은 로드 작업을 기다립니다 — 아직 아무도 읽지 않았으면 이 스레드가 읽습니다(`TaskExecutionThread::CallingThread`).
         * @param cpuAccess `request` 와 같다
         * @return 읽을 수 없으면 nullptr 입니다.
         */
        static shared_ptr<Mesh> load( string_view path, MeshCPUAccess cpuAccess );

        /**
         * @brief 메시 칸(`MeshComponent::_meshID` 철자)의 로드를 요청합니다. `.mesh` 경로만 `request` 로 읽고, 그 밖(내장 도형 이름 · 빈 id)은 메모리에서 바로 만들므로 빈 핸들입니다.
         * @details 메시 칸을 받는 컴포넌트 · 렌더 확장의 규칙 한 곳입니다. 받은 핸들이 다 오면 `resolveRequested` 로 메시를 얻는다.
         */
        static MeshHandle requestAssetPath( string_view meshID, MeshCPUAccess cpuAccess );
        /** @brief `requestAssetPath` 로 받은 @p load 의 메시입니다. 빈 핸들이면 내장 도형(`PrimitiveMeshBuilder::getOrCreatePrimitive`)이고, 얻지 못하면 nullptr 입니다. 기다리지 않는다. */
        static shared_ptr<Mesh> resolveRequested( const MeshHandle& load, string_view meshID );
        /** @brief `requestAssetPath` 를 이 자리에서 기다린 `resolveRequested` 입니다(쿠킹 · 바운드 계산처럼 메시를 그 자리에서 쓰는 곳). */
        static shared_ptr<Mesh> loadAssetOrPrimitive( string_view meshID, MeshCPUAccess cpuAccess );

        /** @brief 워커가 버퍼를 만들고 다시 읽기가 기다릴 디바이스를 붙이거나(엔진이 RHI 를 세울 때) 뗍니다(nullptr). 돌아온 뒤에는 어느 워커도 앞 디바이스를 만지지 않는다. 붙은 디바이스가 있으면 정점을 바꾸기 전에 렌더 스레드를 비운다(`flushRenderThread`) — 옛 정점 버퍼는 지연 해제가 GPU 뒤로 미룬다. */
        void linkDevice( IRHIDevice* pDevice );
        /**
         * @brief 지금 워커 스레드면 @p mesh 의 정점 · 인덱스 버퍼를 붙은 디바이스에 만듭니다. 파일에서 읽은 메시와 실행 중에 워커가 지은 메시(외형 · 지형 · 복셀 · 물 · 파괴)가 같은 길이다.
         * @details 그러지 않으면 처음 그리는 프레임의 `GPUUploadQueue::flush` 가 만들고 게임 스레드가 그것을 기다린다(메시 하나 몇백 us ~ 몇 ms). 언리얼 메시 스트리밍도 버퍼를 비동기 스레드에서 만든 뒤 건다(`CreateBuffers_Async`).
         *          디바이스가 없거나 워커 생성을 못 하는 백엔드(WebGPU) · 워커가 아닌 스레드(결정적 실행 · 동기 로드)는 아무것도 하지 않고, 전과 같이 처음 그릴 때 만든다.
         * @warning 정점 형식 · 스킨 · 구간 · LOD 까지 다 채운 뒤, 남에게 내주기 전에만 부른다 — 내준 메시는 렌더 스레드 · 업로드 큐와 겨루고, 만든 뒤 기하를 다시 넣으면 버퍼를 버린다.
         */
        static void initRHIOnWorker( const Mesh& mesh );

        /** @brief 레지스트리의 종류 이름입니다. `AssetManager::getAssetCache<T>()` 가 이것으로 찾습니다. */
        static constexpr const utf8* kAssetTypeName = "Mesh";
        /** @brief 메시와 표를 세는 용도입니다(로드 작업 · `AssetLoadTable` 이 이 태그 구간에서 돈다 — 요청한 쪽의 용도로 잡히지 않는다). */
        static constexpr MemoryTag kMemoryTag = MemoryTag::Mesh;
        /** @brief 레지스트리의 종류 이름("Mesh")입니다. 에디터 에셋 종류 목록이 이 이름으로 핫 리로드를 보냅니다. */
        const utf8* getAssetTypeName() const override { return kAssetTypeName; }
        /** @brief 그 경로의 메시가 사용 중이면 true 입니다. */
        bool isCached( string_view relativePath ) const override;
        /** @brief 사용 중이면 제자리에서 다시 읽습니다(`reloadShared`). */
        [[nodiscard]] ReloadResult reload( const AssetID& assetID ) const;
        /** @brief 지금 보관 중인 메시 수입니다(놓인 채 유예 중인 것 포함). */
        size_t getCachedCount() const override;
        /** @brief 놓인 지 오래된(`AssetCacheBase::collectUnused`) 메시를 놓습니다. 게임 스레드가 부릅니다. */
        size_t collectUnused( uint32 graceFrames ) override;
        void   dropRetention() override;
        /** @brief 쥔 에셋마다 한 줄입니다(`AssetCacheBase::collectMemoryEntries`). */
        void collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const override;
        /** @brief 캐시와 경고 기록을 비웁니다. 사용 중인 메시는 그대로이고, 다음 요청은 파일을 새로 읽습니다. */
        void clear() override;
        /** @brief `.mesh` 경로면 `request` 의 로드 작업(곧 메시)을 토큰 겸 로드로 내줍니다. 아니면 빈 토큰입니다. */
        AssetPin pinAsset( string_view relativePath ) override;

    private:
        /**
         * @brief 사용 중인 메시를 파일에서 제자리에서 다시 읽습니다. 그 메시를 가진 컴포넌트 모두가 새 정점을 봅니다.
         * @details 틱 밖(게임 스레드)에서만 부릅니다. 바꾸기 전에 에셋 워커를 끝내고(`AssetManager::LoadJobGroup::finishPendingAssetJobs`) 렌더 스레드를 비운다 — 다른 스레드가 읽는 중에 덮지 않는다.
         *          `Mesh::setVertices` 가 내용 번호를 바꾸므로 정점 풀과 업로드 큐가 다시 업로드합니다.
         * @return 사용 중이었고 다시 읽었으면 true. 아무도 쓰지 않거나 읽을 수 없으면(옛 정점 그대로) false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool reloadShared( string_view path );

    private:
        /** @brief `request` 와 `load` 의 본문입니다. 새 로드를 @p placement 에서 시작합니다(동기 API 는 이 자리에서 읽는다 — `TaskExecutionThread`). */
        static MeshHandle requestWith( string_view path, MeshCPUAccess cpuAccess, TaskExecutionThread placement );

        unique_ptr<State> _pState;
    };

    struct MeshAssetFormat;

    /**
     * @brief `AssetRef<MeshAssetFormat>` 은 메시 캐시로 간다. 메시는 제자리에서 다시 읽고(GPU 버퍼 · 렌더 프록시가 같은 객체를 본다) CPU 정점 요청을 받아 공유 캐시와 껍데기가 다르다. 진행 중 로드 표는 같은 `AssetLoadTable` 이다.
     * @details CPU 정점을 쥐는지를 받으므로 인자 없는 `AssetRef::load()` · `request()` 는 멤버가 없어 컴파일되지 않는다 — 쓰는 쪽이 `MeshCPUAccess` 를 정해 `MeshCache::loadAssetOrPrimitive` · `request` 를 직접 부른다.
     */
    template <>
    struct SW_API AssetRefCache<MeshAssetFormat>
    {
    };
} // namespace sw

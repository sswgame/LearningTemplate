/**
 * @file GPUUploadQueue.h
 * @brief GPU 리소스 생성을 렌더 스레드 밖으로 옮기는 큐입니다.
 *
 * @details 렌더 스레드는 그리기만 해야 합니다. 생성은 그리기 전에 이미 끝나 있어야 합니다. 메시를
 *          `GPUScene::upload`(RT) 안에서 처음 그려질 때 만들면 새 메시가 등장한 프레임은 RT 가
 *          정점 버퍼 생성 비용을 통째로 뒤집어씁니다(백엔드 교체처럼 모두 다시 업로드해야 할 때는 더 큽니다).
 *
 *          여기서는 게임 스레드가 "이번 프레임에 그릴 것"을 알고 있으므로, 스냅샷을 내보내기 전에 아직
 *          업로드되지 않은 것을 워커로 넘겨 병렬로 만듭니다. 만들기가 끝난 뒤에 스냅샷이 나가므로 팝인이
 *          없고 프레임 이미지도 그대로입니다(스크린샷 비교가 계속 유효합니다).
 *
 *          RT 경로는 그대로 남습니다. `MeshRenderData::initRHI` 는 이미 올라가 있으면 아무것도 하지 않는 멱등 함수라,
 *          큐가 먼저 만들어 두면 RT 의 그 호출은 확인만 하는 일이 됩니다. 큐가 꺼진 백엔드(WebGPU)나 큐가
 *          미처 다루지 못한 메시는 RT 가 그 자리에서 만듭니다. 이 큐는 앞당기는 장치이지
 *          유일한 경로가 아닙니다. 그래서 이것 때문에 화면이 비는 경우는 없습니다.
 *
 *          워커가 읽거나 지은 메시(`.mesh` · 외형 · 지형 · 복셀 · 물 · 파괴)는 남에게 내주기 전에 버퍼까지 만들므로(`MeshCache::initRHIOnWorker`) 이 큐에 오지 않습니다.
 *          남는 것은 게임 스레드가 그 자리에서 만든 메시, 동기 로드, 정점을 읽으려고(`Keep`)만 읽은 파일 메시를 뒤에 그릴 때, 백엔드 교체 뒤의 메시입니다.
 *
 * @note 왜 렌더 스레드와 워커가 같은 메시를 동시에 만들 수 없는가. 게임 스레드는 스냅샷을 내보내기 전에
 *       flush 하므로, 어떤 메시든 그 메시를 담은 패킷이 렌더 스레드에 닿기 전에 이미 상주합니다. 렌더 스레드가 직전
 *       패킷을 그리며 같은 메시에 `MeshRenderData::initRHI` 를 불러도 그때는 확인만 합니다. 이 불변식이 깨지는 경우는 하나뿐입니다.
 *       flush 를 기다리지 않고 스냅샷을 내보내는 것입니다. 그래서 flush 는 동기입니다.
 *
 * @note 스레드 안전성은 백엔드가 알려 줍니다(`RHICapabilities::_bThreadSafeBufferCreation`). DX12, DX11,
 *       Vulkan 은 버퍼 생성이 디바이스 레벨이고 핸들 테이블도 잠겨 있어 워커에서 안전합니다. OpenGL 은
 *       `glGenBuffers` 가 현재 컨텍스트를 필요로 해, 워커에는 핸들만 내주고 생성을 컨텍스트를 쥔 스레드로 미룹니다
 *       (`OpenGLRHIDevice::createGlBuffer`). 워커가 컨텍스트를 기다리지 않으므로 렌더 스레드와 겨루지 않습니다.
 *       WebGPU 는 큐가 요청을 받지 않고 렌더 스레드가 그 프레임에 만듭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    class IRHIDevice;
    class Mesh;
    class TaskSubsystem;

    /**
     * @class GPUUploadQueue
     * @brief 업로드되지 않은 GPU 리소스를 모아 워커에서 만들어 둡니다.
     * @note 게임 스레드에서만 요청하고 flush 합니다. 큐 자체는 잠그지 않습니다. 잠금이 필요해지는 순간
     *       "누가 이 큐를 쓰는가" 가 흐려진 것이므로, 그때 소유를 다시 보십시오.
     */
    class SW_API GPUUploadQueue
    {
    public:
        GPUUploadQueue()  = default;
        ~GPUUploadQueue() = default;

        GPUUploadQueue( const GPUUploadQueue& )            = delete;
        GPUUploadQueue& operator=( const GPUUploadQueue& ) = delete;

        /**
         * @brief 디바이스와 태스크 매니저를 연결합니다. 백엔드 교체 뒤에도 다시 부릅니다.
         * @details 디바이스가 바뀌면 쌓여 있던 요청은 옛 디바이스의 것이므로 버립니다. 새 디바이스에 필요한
         *          메시는 다음 프레임의 GT 가 다시 요청합니다(상주 판단이 세대 기반이라 자동으로 걸립니다).
         */
        void linkDevice( IRHIDevice* pDevice, TaskSubsystem* pTaskManager );

        /** @brief 메시를 업로드 대상으로 등록합니다. 이미 업로드되어 있으면 아무 일도 하지 않습니다. */
        void requestMesh( const shared_ptr<Mesh>& mesh );

        /**
         * @brief 쌓인 요청을 실제로 만듭니다. 끝날 때까지 기다립니다.
         * @details 워커가 병렬로 만들고 게임 스레드가 기다립니다. RT 가 직렬로 만들던 것을 GT 가 병렬로
         *          기다리는 것으로 바꾼 것입니다. 기다리는 이유는 프레임 이미지를 바꾸지 않기 위해서입니다.
         * @return 이번에 실제로 만든 개수입니다.
         */
        uint32 flush();

        /**
         * @brief 이 큐가 메시(동적 메시 밖)의 정점 버퍼를 만드는 쪽이면 true 입니다 — 워커 생성을 허용하는 백엔드입니다.
         * @details 메시 하나를 만드는 쪽은 하나다. 이 값이 참인 패킷의 메시는 렌더 스레드가 다시 만들지 않는다(`GPUSceneSnapshot::_bMeshesCreatedBeforeHandoff`).
         */
        bool shouldCreateMeshes() const;

    private:
        /** @brief 워커가 쓰는 디바이스입니다. 소유하지 않습니다. */
        IRHIDevice* _pDevice{ nullptr };
        /** @brief 병렬 생성을 돌릴 태스크 매니저입니다. 소유하지 않습니다. */
        TaskSubsystem* _pTaskManager{ nullptr };
        /** @brief 이번 프레임에 만들 메시입니다. 소유권도 함께 보관합니다. 워커가 만드는 동안 게임 스레드가 놓아도 메시가 사라지면 안 되기 때문입니다. */
        vector<shared_ptr<Mesh>> _listPendingMesh;
        /** @brief `_listPendingMesh` 에 든 메시입니다 — 같은 메시의 되풀이 요청을 거른다(목록을 훑으면 새 메시가 많은 프레임이 제곱으로 는다). */
        unordered_set<const Mesh*> _uniquePendingMesh;
        /** @brief 이 백엔드가 워커 생성을 허용하면 1 입니다. 0 이면 큐는 요청을 받지 않습니다. */
        uint8 _bParallel{ SW_FALSE };
    };
} // namespace sw

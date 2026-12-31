/**
 * @file DrawSnapshotHandoff.h
 * @brief UI 스레드가 만든 draw 스냅샷 슬롯을 렌더 스레드에 넘기는 약속을 한 곳에 둔 상태 기계입니다. 약속은 쓸 칸 받기, 게시, 렌더 시작, 렌더 끝, 포기입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"

#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @class DrawSnapshotHandoff
     * @brief draw 스냅샷 슬롯 `constant::render::kMaxFrameCountInFlight` 개를 두고, UI 스레드가 다음 UI 프레임을 만드는 동안 렌더 스레드가 앞 스냅샷을 그리게 합니다.
     * @details 낸 차례대로 그리는 큐다. 값은 셋이다. 게시 슬롯(UI 가 마지막으로 낸 슬롯), 게시 대기 수(냈고 렌더 스레드가 아직 집지 않은 슬롯 수 — 게시 슬롯부터 거꾸로 센다),
     *          렌더 슬롯(렌더 스레드가 집어 그리는 슬롯, 없으면 `kInvalidSlot`). 셋은 잠금 하나로 함께 바뀐다.
     *
     *          한 프레임의 흐름은 이렇다.
     *          1. UI 스레드: `waitForWriteSlot`. 게시 슬롯의 다음 슬롯을 받는다. 그 슬롯을 아직 그리지 않았거나 그리는 중이면 비기를 기다린다.
     *          2. UI 스레드: 그 슬롯에 스냅샷을 쓴 뒤 `publish`. 기다리지 않는다. 앞에 낸 것을 덮지 않고 뒤에 선다(UI 캡처 요청 · 해제 순서가 스냅샷마다 실려 있어 건너뛸 수 없다).
     *          3. 렌더 스레드: `beginRender`. 기다리는 것 가운데 가장 먼저 낸 슬롯을 집어 그린다. 없으면 게시 슬롯을 다시 그린다(present 마다 UI 를 그린다).
     *          4. 렌더 스레드: present 뒤 `endRender`. 이 프레임 몫의 슬롯 하나를 놓는다(그리지 못했으면 그 하나를 건너뛴다).
     *          스냅샷과 패킷은 하나씩 짝이다 — k 번째 렌더 프레임이 k 번째 스냅샷을 그린다.
     *
     *          게시가 기다리지 않는 까닭: UI 스레드가 얼마나 앞설지는 패킷 링이 정한다(`RenderThread::submit` 이 앞 패킷이 끝나기를 기다린다). 게시도 따로 기다리면 렌더 스레드가 아직 집지
     *          않은 동안 게임 틱 · 패킷 짓기가 시작되지 못하고, 렌더 스레드는 그 패킷을 기다린다. 링이 허락하는 만큼 앞서면 남은 스냅샷은 둘이라 슬롯 셋에서 `waitForWriteSlot` 도 서지 않는다.
     *
     *          불변식 1. 렌더 스레드가 읽는 슬롯은 UI 스레드가 쓰지 않는다. 렌더 스레드는 게시한 슬롯만 집고, UI 는 게시 대기도 렌더 중도 아닌 슬롯만 쓴다.
     *          렌더 스레드는 살아 있는 ImGui 상태를 읽지 않고 스냅샷만 읽는다(`EditorDrawDataSnapshot` · `ImGuiRenderer::queueTextureUpdates`).
     *
     *          불변식 2. 포기(`abandon`)는 에디터 인스턴스를 없앨 때만 한다. 포기는 "렌더 스레드가 이 슬롯을 집고 끝낸다" 는 약속을 렌더 스레드 없이 푼다.
     *          렌더 워커를 비운 뒤라도 인스턴스가 살아 있으면 게시 대기는 아직 렌더 스레드에 제출되지 않은 프레임의 것일 수 있다(게임 모듈 리로드).
     *          인스턴스를 없앨 때는 그 프레임을 그릴 쪽이 없으므로 풀어야 종료 단계의 `waitForIdle` 이 반환한다.
     *
     *          기다림은 `ThreadUtil::yield` 로 돈다. 렌더 스레드가 한 프레임 안에 끝내는 짧은 기다림이기 때문이다. 상한(60 초)을 넘으면 렌더 스레드가 멈춘 것으로 보고 멈춘다.
     */
    REFLECT( DevReflect )
    class DrawSnapshotHandoff
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 렌더 슬롯이 없음을 뜻하는 값입니다. */
        static constexpr uint32 kInvalidSlot = constant::InvalidIndex::kUint32;
        // 슬롯 수는 인플라이트 프레임 수와 같은 개념이므로 constant::render::kMaxFrameCountInFlight 를 직접 쓴다. 별칭을 두지 않는다.
        static_assert( constant::render::kMaxFrameCountInFlight >= 2, "draw 스냅샷은 최소 2개(더블 버퍼) 이상이어야 합니다." );

        // ------------------------------------------------------------------------------
        // 1) 수명
        // ------------------------------------------------------------------------------
        /** @brief 게시 슬롯 0, 렌더 슬롯 없음, 게시 대기 없음으로 시작합니다. 첫 게시는 슬롯 1 에 씁니다. */
        DrawSnapshotHandoff();

        DrawSnapshotHandoff( const DrawSnapshotHandoff& )            = delete;
        DrawSnapshotHandoff& operator=( const DrawSnapshotHandoff& ) = delete;

        // ------------------------------------------------------------------------------
        // 2) UI 스레드
        // ------------------------------------------------------------------------------
        /** @brief 이번 프레임에 쓸 슬롯(게시 슬롯의 다음)을 반환합니다. 렌더 스레드가 그 슬롯을 다 그리지 않았으면 놓을 때까지 기다립니다. */
        uint32 waitForWriteSlot() const;
        /** @brief `waitForWriteSlot` 이 준 슬롯을 다 썼음을 알립니다. 기다리지 않고 앞에 낸 슬롯들 뒤에 세웁니다. */
        void publish( uint32 slot );
        /**
         * @brief 낸 스냅샷을 렌더 스레드가 모두 집어 다 그릴 때까지 기다립니다. 렌더 스레드의 `endRender` 나 `abandon` 이 풀어 줍니다.
         * @details 보조 창의 스왑체인을 바꾸기 전(`ImGuiRenderer`)처럼 낸 스냅샷이 가리키는 자원을 UI 스레드가 바꿀 때만 쓴다 — 프레임마다 기다리지 않는다.
         */
        void waitForIdle() const;

        // ------------------------------------------------------------------------------
        // 3) 렌더 스레드
        // ------------------------------------------------------------------------------
        /** @brief 이번 프레임에 그릴 슬롯(기다리는 것 가운데 가장 먼저 낸 것, 없으면 게시 슬롯)을 반환합니다. 반환한 슬롯은 `endRender` 까지 UI 스레드가 쓰지 않습니다. */
        uint32 beginRender();
        /**
         * @brief 렌더 프레임이 끝났음을 알립니다. 이 프레임 몫의 스냅샷 하나를 끝냅니다.
         * @details 렌더 스레드는 프레임 본문이 멈춰 `beginRender` 를 건너뛴 프레임에도 이것을 부른다 — 그때는 그 프레임 몫(가장 먼저 낸 것)만 건너뛴다.
         *          그 뒤에 낸 스냅샷은 다음 패킷의 몫이라 남긴다. 패킷마다 하나씩 끝나므로 그리지 못하는 프레임이 이어져도 UI 스레드가 `waitForWriteSlot` · `waitForIdle` 에서 멈추지 않는다.
         */
        void endRender();

        // ------------------------------------------------------------------------------
        // 4) 인스턴스를 없앨 때
        // ------------------------------------------------------------------------------
        /** @brief 렌더 스레드 없이 렌더 슬롯과 게시 대기를 풉니다. 렌더 워커를 비운 뒤, 에디터 인스턴스를 없앨 때만 부릅니다(불변식 2). */
        void abandon();

    private:
        /** @brief 렌더 슬롯도 게시 대기도 없으면 true 입니다. */
        FUNCTION( TestCallable )
        bool isIdle() const;

    private:
        mutable mutex         _mutex;
        uint32 _publishedSlot SW_GUARDED_BY( _mutex );
        uint32 _renderingSlot SW_GUARDED_BY( _mutex );
        uint32 _pendingCount  SW_GUARDED_BY( _mutex );
    };
} // namespace sw::editor

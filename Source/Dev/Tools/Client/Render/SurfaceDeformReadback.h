/**
 * @file SurfaceDeformReadback.h
 * @brief 표면 변형 층(`SurfaceDeformLayer`)의 텍스처를 CPU 로 읽어 자동화 감시 값에 내는 개발 전용 조각입니다 — 층의 칸은 GPU 에만 있다.
 * @details 감시 값(게임 스레드)이 요청하고(`SurfaceDeformSnapshotRequest::findOrRequest`) 렌더 스레드가 프레임 끝에 읽는다(`SurfaceDeformReadback::update`). 결과는 몇 프레임 늦다.
 *          사본은 요청한 때까지 넣은 자국 · 물결이 다 풀린 프레임의 것이다 — 요청보다 앞선 프레임을 읽으면 방금 낸 물결을 두고 "잔잔하다" 고 답한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Client/Render/PendingTextureRead.h"

namespace sw
{
    class IRHIDevice;
    class SurfaceDeformLayer;

    /** @struct SurfaceDeformSnapshot @brief 한 프레임의 표면 변형 텍스처와 그 창입니다. */
    struct SurfaceDeformSnapshot
    {
        vector<uint8>     _listByte{};       ///< RGBA8 픽셀
        RHITextureMipSpan _layout{};         ///< 크기와 행 바이트
        float4            _params{};         ///< `SurfaceDeformLayer::makeShaderParams` — (창 최소 x, 창 최소 z, 1 / 창 너비, 깊이 범위)
        uint64            _frameSerial{ 0 }; ///< 텍스처가 풀린 층의 프레임 번호
    };

    /** @class SurfaceDeformSnapshotRequest @brief 사본 요청과 결과의 칸입니다(`RenderDebugRegistrySubsystem` 이 든다). 요청은 하나이고 층이 바뀌면 새로 시작한다. */
    class SW_DEV_TOOLS_API SurfaceDeformSnapshotRequest
    {
    public:
        /**
         * @brief 층 @p pLayer 의 사본을 찾습니다. 없으면 요청해 두고 nullptr 입니다 — 다음 프레임에 다시 묻는다(게임 스레드).
         * @details 받은 사본은 그 게임 프레임 동안만 답한다. 다음 프레임의 물음은 새 사본을 요청한다.
         */
        [[nodiscard]] shared_ptr<const SurfaceDeformSnapshot> findOrRequest( const shared_ptr<SurfaceDeformLayer>& pLayer );
        /** @brief 아직 답하지 않은 요청의 층과, 사본이 담아야 할 가장 이른 프레임 번호입니다. 없으면 nullptr 입니다(렌더 스레드). */
        [[nodiscard]] shared_ptr<SurfaceDeformLayer> findPending( uint64& outMinimumSerial ) const;
        /** @brief 층 @p layer 의 사본을 냅니다. 그사이 요청이 다른 층 · 뒤 프레임으로 바뀌었으면 버린다(렌더 스레드). */
        void publish( const weak_ptr<SurfaceDeformLayer>& layer, SurfaceDeformSnapshot&& snapshot );

    private:
        mutable mutex                                      _mutex;
        weak_ptr<SurfaceDeformLayer> _layer                SW_GUARDED_BY( _mutex );
        shared_ptr<const SurfaceDeformSnapshot> _pSnapshot SW_GUARDED_BY( _mutex );
        uint64 _minimumSerial                              SW_GUARDED_BY( _mutex ){ 0 };
        uint64 _answeredSerial                             SW_GUARDED_BY( _mutex ){ 0 }; ///< 사본을 처음 내준 게임 프레임(0 이면 아직 내주지 않았다)
    };

    /** @class SurfaceDeformReadback @brief 요청을 받아 텍스처를 읽는 렌더 쪽입니다. 읽기 티켓은 장치의 것이라 검사 셋(`RenderDebugChecks`)이 든다. */
    class SurfaceDeformReadback
    {
    public:
        /** @brief 요청이 있으면 읽기를 내고, 낸 읽기가 끝났으면 사본을 냅니다. 프레임 끝(endFrame 뒤)에 부른다. */
        void update( IRHIDevice& device, SurfaceDeformSnapshotRequest& request );
        /** @brief 낸 읽기를 버립니다(장치보다 먼저). 여러 번 불러도 된다. */
        void release();

    private:
        PendingTextureRead           _read{};
        SurfaceDeformSnapshot        _snapshot{}; ///< 읽는 중인 사본(픽셀은 읽기가 끝나면 찬다)
        weak_ptr<SurfaceDeformLayer> _layer{};    ///< 읽는 중인 층
    };
} // namespace sw

/**
 * @file FrameDebugDrawEvent.h
 * @brief 프레임 디버거(멈춤 지점 · 드로우 기록)와 프레임 통계의 값 형식입니다. 우편함 서비스(`RenderDebugRegistrySubsystem`) 없이 값만 보는 곳(에디터 창의 ViewState)이 이 헤더를 본다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Renderer/Scene/GPUMeshBatchBinding.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief GPU 컬링 슬롯 하나가 무엇을 위한 시점인지입니다. 같은 종류가 여럿이면 번호(`RenderViewCullStats::_index`)로 가린다. */
    ENUM()
    enum class RenderCullViewType : uint8
    {
        SceneView = 0, ///< 장면을 그리는 시점(번호 0 이 주 시점, 나머지는 CCTV · PiP 같은 추가 뷰)
        ViewShadow,    ///< 그 시점의 합친 그림자 볼륨(번호는 시점과 같다)
        SunCascade,    ///< 주 시점 태양 캐스케이드
        LocalShadow,   ///< 점광 · 스폿 그림자 타일(점광은 면마다)
        RainOcclusion, ///< 비 가림 맵
        VirtualShadow, ///< 가상 그림자 레벨
        Count,
    };

    /**
     * @brief GPU 컬링 시점 하나의 한 프레임 결과입니다(`PassVisibilityReadback` 이 몇 프레임 늦게 되읽은 값).
     * @details 본 수는 셋의 합이다. 패스 · 레이어로 뺀 칸은 셰이더가 세지 않는다.
     */
    struct RenderViewCullStats
    {
        RenderCullViewType _type{ RenderCullViewType::SceneView };
        uint32             _index{ 0 };
        uint32             _visibleInstances{ 0 };
        uint32             _frustumCulled{ 0 };
        uint32             _occluded{ 0 }; ///< 장면을 그리는 시점만 가림을 본다(그림자는 늘 0)
    };

    /** @brief 프레임 디버거의 멈춤 지점입니다. 주 시점의 씬 드로우에만 듣는다(렌더 타깃 창이 보는 풀과 같다). */
    struct FrameDebuggerSettings
    {
        string _stopPass;             ///< 멈출 패스(주 시점 뷰 그래프의 패스 이름). 그래프에 없으면 아무것도 건너뛰지 않는다
        uint32 _stopDraw{ 0 };        ///< 그 패스 안에서 이 번호(0 부터)의 드로우까지 그린다
        uint8  _bEnabled{ SW_FALSE }; ///< 꺼져 있으면 기록도 건너뛰기도 없다
    };

    /** @brief 드로우 하나의 기록입니다(값만 — 다른 스레드로 복사한다). */
    struct FrameDebugDrawEvent
    {
        string                           _passName;
        shared_ptr<const vector<string>> _pListBinding;         ///< PSO 의 바인딩(리플렉션 이름 · 레지스터 · 종류 · 구조 보폭 · CB 멤버) 한 줄씩. 같은 PSO 의 드로우가 한 벌을 나눠 든다(드로우마다 글을 복사하지 않는다). 바인딩 레이아웃이 없으면 nullptr
        uint64                           _pso{ 0 };             ///< 건 PSO 핸들
        uint64                           _triangleCount{ 0 };   ///< 삼각형 상한(인덱스 / 3 × 가시 칸 — GPU 컬링 전의 값)
        uint32                           _drawIndex{ 0 };       ///< 그 패스 안 번호
        uint32                           _passOrder{ 0 };       ///< 그 패스의 실행 순서(주 시점 뷰 그래프에 없는 패스는 `MathUtil::kMaxUInt32` — 목록 끝)
        uint32                           _indexCount{ 0 };      ///< 묶음 머리 배치의 인덱스 수
        uint32                           _groupCount{ 0 };      ///< 멀티 드로우 한 번에 묶인 배치 수
        uint8                            _bSkipped{ SW_FALSE }; ///< 멈춤 지점 뒤라 그리지 않았다
    };

    /** @brief 메시 · 머티리얼 하나의 주 시점 씬 배치 합입니다. */
    struct RenderBatchStats
    {
        string _name; ///< 메시는 원본 에셋 id(코드로 만든 것은 `(generated)` 하나), 머티리얼은 머티리얼 이름
        uint64 _batchCount{ 0 };
        uint64 _triangleCount{ 0 }; ///< 삼각형 상한의 합
    };

    /** @brief 주 시점 씬 드로우의 프레임 통계입니다. */
    struct RenderFrameStats
    {
        /** @brief 패스 하나의 주 시점 씬 드로우 합입니다. */
        struct PassStats
        {
            string _passName;
            uint64 _drawCount{ 0 };
            uint64 _triangleCount{ 0 }; ///< 삼각형 상한의 합
        };

        uint64                   _drawCount{ 0 };     ///< 낸 드로우(멀티 드로우는 한 번)
        uint64                   _triangleCount{ 0 }; ///< 삼각형 상한의 합
        uint64                   _serial{ 0 };        ///< 공개 번호(0 이면 아직 없다)
        vector<PassStats>        _listPass;           ///< 드로우를 낸 패스만, 삼각형이 많은 것 먼저(같으면 이름순)
        vector<RenderBatchStats> _listMesh;           ///< 낸 배치의 메시별 합, 삼각형이 많은 것 먼저(같으면 이름순)
        vector<RenderBatchStats> _listMaterial;       ///< 낸 배치의 머티리얼별 합, 같은 순서
        /** @brief 까닭(`DrawGroupBreak` 번호)마다, 앞 묶음에 붙지 못하고 새 멀티 드로우가 시작된 횟수입니다. */
        uint32 _arrGroupBreak[static_cast<uint32>( DrawGroupBreak::Count )]{};
        uint32 _shadowViewCount{ 0 }; ///< 주 시점이 그린 그림자 뷰 수(캐스케이드 + 점광 · 스폿 타일)
    };
} // namespace sw

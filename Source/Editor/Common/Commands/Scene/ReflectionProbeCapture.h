/**
 * @file ReflectionProbeCapture.h
 * @brief 반사 프로브 베이크의 GPU 찍기입니다. 프로브 위치에서 씬을 면 여섯으로 그려(HDR) 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeFaceSet.h"

namespace sw
{
    class ReflectionProbeComponent;
    class RenderThread;
    class Scene;

    /**
     * @struct ReflectionProbeCapture
     * @brief 반사 프로브 베이크의 찍기입니다. 프로브 위치에 90° 정사각 카메라를 두고 면마다 디퍼드 파이프라인으로 그려 조명 결과(`LitColor`, 후처리 앞의 HDR)를 읽습니다.
     *        CPU 로 접고 거르는 일은 `ReflectionProbeFaceSet::makeProbeData` 입니다(에디터가 워커에 맡긴다).
     * @details 렌더러는 자기 것(`SceneCapture`)이라 주 렌더러의 상태를 건드리지 않는다(`PortraitRenderer` 와 같은 격리). 씬은 찍을 씬 그대로다 — 찍는 동안만
     *          카메라 오브젝트 하나를 씬에 두고 컷 자리(`CameraRegistry::setCutCamera`)를 쥔 뒤 지운다(놓으면 앞의 컷 · 직접 고른 카메라가 그대로 이어진다).
     *          포워드가 아니라 디퍼드인 까닭: 포워드 파이프라인의 SceneColor 는 RGBA8 이라 1 을 넘는 빛이 잘린다. 디퍼드의 LitColor 는 RGBA16F 이고 하늘 · 반투명까지 들어간 뒤다.
     *          찍기 렌더러는 `captureProbes` 한 번 동안만 사는 지역 값이다.
     */
    struct ReflectionProbeCapture
    {
        /**
         * @brief @p renderThread 로 찍기 렌더러(엔진 기본 디퍼드 파이프라인)를 만들고 프로브마다 면 여섯을 찍습니다(GPU 일만). 게임 스레드에서 부릅니다.
         *        @p outListFaceSet 은 @p listProbe 와 같은 순서이고, 실패한 프로브의 자리는 빈 결과입니다. 처음 실패한 프로브에서 멈추고 그 까닭을 돌려줍니다.
         * @details 면 크기 · 옥타헤드럴 크기 · 표본 수는 프로브의 칸이다(`ReflectionProbeComponent`). 찍은 위치는 프로브의 월드 위치다.
         */
        [[nodiscard]] static expected<void> captureProbes( RenderThread& renderThread, Scene& scene, const vector<ReflectionProbeComponent*>& listProbe,
                                                           vector<ReflectionProbeFaceSet>& outListFaceSet );
    };
} // namespace sw

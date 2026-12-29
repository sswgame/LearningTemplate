/**
 * @file PortraitRenderer.h
 * @brief 프리팹 하나를 따로 떨어진 스튜디오(자기 씬, 카메라, 조명, 렌더러)에서 그려 초상화(썸네일) 이미지를 얻습니다.
 * @details 굽기(`--render-portraits`)는 개발 도구만 해서 DevTools 클라이언트 부분에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Renderer/Capture/SceneCapture.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHIDevice;
    class RenderThread;

    /** @brief 초상화 한 장의 요청입니다. 프리팹, 크기, 카메라 각도, 여백을 담습니다. */
    struct PortraitRequest
    {
        string  _prefabPath{};
        uint32  _width{ 256 };
        uint32  _height{ 256 };
        float32 _yaw{ 0.55f };         ///< 대상 정면(+Z)에서 +X 쪽으로 돈 카메라 각(rad)
        float32 _pitch{ 0.2f };        ///< 내려다보는 각(rad)
        float32 _fieldOfViewY{ 0.6f }; ///< 수직 시야각(rad)
        float32 _padding{ 1.15f };     ///< 경계 구 반지름에 곱하는 여백
        float4  _backgroundColor{ 0.10f, 0.11f, 0.13f, 1.0f };
    };

    /** @brief GPU 에서 읽은 초상화 한 장입니다(계약 포맷 RGBA8, 행 사이에 빈틈이 있을 수 있다). RGBA 로 옮기기는 다른 캡처와 같은 `RenderTargetImageFile::unpackRGBA8` 이 한다. */
    struct PortraitCapture
    {
        vector<uint8> _bytes{};
        uint32        _width{ 0 };
        uint32        _height{ 0 };
        uint32        _rowBytes{ 0 }; ///< 한 행의 바이트(너비 × 4 보다 클 수 있다)
    };

    /**
     * @class PortraitRenderer
     * @brief 프리팹을 스튜디오 씬에 스폰해 경계 구에 맞춘 카메라와 키 라이트, 채움 조명으로 그리고, 화면에 나간 이미지(RGBA8)를 돌려줍니다.
     * @details 격리 방식: 따로 만든 씬 + 따로 만든 렌더러. 엔진 루프는 활성 씬 하나만 틱하고 그리므로, 스튜디오 씬은 씬 매니저에 등록하지 않습니다.
     *          틱하지 않고 플레이어 화면에 나오지 않으며, 조명은 스튜디오의 빛뿐입니다. 렌더러도 자기 것(`SceneCapture`: GPUScene, 트랜지언트, 출력 타깃,
     *          PSO)이라 주 렌더러의 상태를 건드리지 않습니다. 숨김 레이어(같은 씬에 두고 마스크로 가리기)는 고르지 않았습니다. 조명, 그림자, 후처리가 씬
     *          전체의 것이라 스튜디오가 게임의 해와 점광을 받고, 게임 화면이 스튜디오의 빛을 받기 때문입니다. 다중 월드가 생기면 스튜디오가 미리보기 월드가 됩니다.
     *
     *          스레드: 게임 스레드에서 부릅니다. 스튜디오 씬은 게임 스레드가 짓고, 그리기 · 읽기는 `SceneCapture` 가 렌더 스레드 명령으로 한다.
     *          한 장마다 디바이스 프레임을 몇 번 열고 닫으며 GPU 를 기다립니다(프레임 경로가 아닙니다).
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API PortraitRenderer
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 초상화 한 변의 범위(픽셀)입니다. 명령줄 `--portrait-size` 범위(`DevToolsArgumentList.xxx`)가 같은 값이고 PortraitRenderer.cpp 가 static_assert 로 맞춘다. */
        static constexpr uint32 kMinSize = 16;
        static constexpr uint32 kMaxSize = 4096;

        PortraitRenderer();
        ~PortraitRenderer();

        PortraitRenderer( const PortraitRenderer& )            = delete;
        PortraitRenderer& operator=( const PortraitRenderer& ) = delete;

        /**
         * @brief @p prefabList(쉼표로 여럿)의 프리팹마다 초상화를 그려 @p outputFolder(비면 `Portraits`)에 `<이름>.portrait.dds` 와 `.png` 로 씁니다(`--render-portraits`, App 이 부른다). 하나라도 실패하면 false 입니다.
         * @details 스튜디오 하나를 세워 장마다 `renderPrefab` 으로 그리고 읽으며(@p renderThread 의 명령), 옮기기 · 인코딩 · 쓰기는 워커가 한다. 게임 스레드에서, 모듈(게임 컴포넌트 타입)이 로드된 뒤에 부릅니다.
         *          @p size 가 `kMinSize` ~ `kMaxSize` 밖이면 오류를 남기고 false 입니다. @p services 는 스튜디오 씬을 지을 묶음입니다.
         */
        [[nodiscard]] static bool renderPrefabList( RenderThread& renderThread, const SceneEngineSubsystems& services, string_view prefabList, const AbsolutePath& outputFolder,
                                                    uint32 size );

    private:
        /** @brief 초상화 파일 이름의 기본 부분입니다. 경로의 마지막 조각에서 첫 점 앞까지입니다(`game/heroes/hero.prefab.xml` → `hero`). */
        static string_view makeFileStem( string_view prefabPath );
        /**
         * @brief 이 디바이스로 스튜디오 렌더러(포워드 파이프라인)를 만듭니다.
         * @param services 스튜디오 씬을 지을 엔진 서비스 묶음(씬 매니저의 것)입니다. 에셋 매니저와 기본 에셋 칸이 비면 false 입니다 — 전역 표를 다시 찾지 않습니다.
         */
        [[nodiscard]] bool initialize( RenderThread& renderThread, const SceneEngineSubsystems& services );
        void               shutdown();
        /**
         * @brief 프리팹 한 장을 그려 GPU 에서 읽은 그대로 @p outCapture 에 담습니다(GPU 일만 - 옮기기는 `RenderTargetImageFile::unpackRGBA8`). 프리팹을 못 읽거나 그릴 메시가 없으면 false 입니다.
         * @details 카메라는 대상의 경계 구(메시마다 로컬 경계 상자를 월드로 옮긴 것을 모두 덮는 구)를 시야각에 맞춰 물러납니다. 대상 크기가 달라도 같은 화면 비율입니다.
         */
        [[nodiscard]] bool renderPrefab( const PortraitRequest& request, PortraitCapture& outCapture );
        /**
         * @brief @p prefabList(쉼표로 여럿, 앞뒤 공백은 뗀다)를 프리팹 경로 목록으로 나눕니다. `renderPrefabList` 가 그리기 전에 부른다.
         * @return 두 프리팹의 초상화 파일 이름(`makeFileStem`)이 같으면 `AlreadyExists` 이고 대상은 뒤의 경로입니다 — 같은 파일에 두 장을 쓰게 된다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static expected<vector<string>> parsePrefabList( string_view prefabList );

    private:
        SceneCapture          _capture;  ///< 그리기 · 읽기(렌더 스레드 명령)
        SceneEngineSubsystems _services; ///< `initialize` 가 받은 묶음(빌림). 스튜디오 씬과 프리팹 · 머티리얼 캐시를 이것으로 찾는다
    };
} // namespace sw

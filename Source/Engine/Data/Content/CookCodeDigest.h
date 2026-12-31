/**
 * @file CookCodeDigest.h
 * @brief 쿠커 코드의 내용 지문입니다. 빌드가 소스를 해시해 만듭니다(`Scripts/generators/build_steps.py`, 입력 목록 `Config/Build/CookCodeInputs.json`).
 * @details 쿠킹 재사용 판단에 쿠커 번호를 사람이 올리지 않는다 — 언리얼 DDC 의 손 버전(`DDC_VER`)은 올리는 것을 잊으면 옛 결과를 쓴다. 코드가 바뀌면 지문이 바뀌어 저절로 다시 굽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @brief 쿠킹 작업 · 임포터 하나입니다. 작업 키의 쿠커 이름과 코드 지문을 찾는 입력 목록의 키가 여기서 나온다(`CookCodeDigest::getName` · `find`).
     * @details 글 이름을 받으면 오타가 실행 중 계약 위반으로만 드러났다. 열거라 컴파일이 막는다. 열거자와 이름(`getName`)은 아래 표 하나에서 나온다 — `EnumNameCache::getEnumName` 은 타입 표가 서기 전(정적 등록) · 엔진 없이 "Unknown" 이다.
     *          `PackDependency`(팩에 담을 파일 고르기)와 `PackGameRules`(게임 쿠킹 규칙 합치기)의 코드 지문은 `Pack` 의 것이다. `Shader` 의 코드 지문 입력은 `ShaderCompiler` 줄이고,
     *          작업 키에는 도구 지문을 쓴다(`CookJobDesc::makeShader`).
     */
#define SW_COOKER_ID_TABLE( X )   \
    X( Scene )                    \
    X( SceneSplineRoad )          \
    X( SceneSplineRoadCollision ) \
    X( SceneTerrainLayers )       \
    X( SceneWaterSurface )        \
    X( ScenePreload )             \
    X( SceneHLODMesh )            \
    X( Prefab )                   \
    X( NavMesh )                  \
    X( Localization )             \
    X( VertexAnimation )          \
    X( Pack )                     \
    X( PackDependency )           \
    X( PackGameRules )            \
    X( Shader )                   \
    X( TextureImport )            \
    X( ModelImport )              \
    X( HeightfieldImport )        \
    X( OutfitAtlasImport )        \
    X( LipSyncImport )            \
    X( GroomImport )

#define SW_COOKER_ID_ENUMERATOR( Name ) Name,
    ENUM()
    enum class CookerID : uint8
    {
        SW_COOKER_ID_TABLE( SW_COOKER_ID_ENUMERATOR )
        Count,
    };
#undef SW_COOKER_ID_ENUMERATOR

    /** @struct CookCodeDigest @brief 생성 표를 읽습니다. 지문이 바뀌면 이 파일의 .cpp 만 다시 컴파일됩니다. */
    struct SW_API CookCodeDigest
    {
        /** @brief 생성 표의 한 줄입니다. */
        struct Row
        {
            const utf8* _pName;
            uint64      _digest;
        };

        /** @brief @p cooker 의 이름입니다(작업 키의 쿠커 이름 · 쿠킹 변환 표의 이름). */
        [[nodiscard]] static const utf8* getName( CookerID cooker );
        /** @brief @p cooker 의 코드 지문입니다(입력 목록 `Config/Build/CookCodeInputs.json` 의 그 키). 목록에 없으면 0 입니다(`CookJobDesc` 가 0 을 받지 않는다). */
        [[nodiscard]] static uint64 find( CookerID cooker );
        /** @brief 설치된 셰이더 도구의 버전 글입니다(`directx-dxc <판>; dawn <판>` — DXC 와 Tint, vcpkg 설치 기록에서 읽는다). 도구 지문이 섞는다. */
        [[nodiscard]] static const utf8* getShaderCompilerVersion();
    };
} // namespace sw

/**
 * @file AssetIdentityProjectRules.h
 * @brief 정체성 규칙 파일(`AssetIdentityRules::kConfigFile`)의 읽기와, 기동이 읽어 둔 이 프로젝트의 규칙입니다.
 * @details 규칙 형식(`AssetIdentityRules`)은 직렬화 폴더에 있고 설정을 모른다. 설정 읽기(`ConfigSubsystem`)가 직렬화를 include 하므로 읽기는 에셋 폴더의 이 형식이 맡는다.
 *          직렬화 · 현지화 폴더의 저장은 이 형식 대신 기동이 넣어 준 `AssetComposition::writeAssetText` 를 지난다(여기를 include 하면 층 안 순환이다, 린트 `layers`).
 *          언리얼도 AssetRegistry 모듈이 설정을 읽고 CoreUObject 는 읽지 않는다. keep-old-name
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/CoreFwd.h"

namespace sw
{
    struct AssetIdentityRules;

    /**
     * @struct AssetIdentityProjectRules
     * @brief 프로젝트 정책 파일의 정체성 규칙을 읽고 내주는 정적 함수 묶음입니다.
     */
    struct SW_API AssetIdentityProjectRules
    {
        /** @brief 프로젝트 루트 @p projectRoot 의 규칙 파일을 @p outRules 에 읽습니다. 없거나 칸이 빠지면 오류를 남기고 false 이고 @p outRules 는 그대로입니다(기본 규칙으로 대신하지 않는다). */
        [[nodiscard]] static bool load( const AbsolutePath& projectRoot, AssetIdentityRules& outRules );
        /**
         * @brief 이 프로젝트의 규칙입니다(`ProcessRoots::_project`). 소스 트리에서 뜬 프로세스의 기동이 읽어 두고(`EngineStartupSettings`) 그 뒤로 바뀌지 않는다. 못 읽으면 기동이 멈춘다.
         * @details 임포터와 에디터의 종류 판정이 원본 확장자(`isImportSource`)를 물을 때 쓴다. 워커 · 정적 규칙 표에서도 물어 서비스 범위를 찾지 않는다. 패키지(개발 정책 파일이 없다)에서 부르면 멈춘다.
         */
        [[nodiscard]] static const AssetIdentityRules& get();
    };
} // namespace sw

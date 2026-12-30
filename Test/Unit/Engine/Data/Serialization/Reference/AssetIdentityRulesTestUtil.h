/**
 * @file AssetIdentityRulesTestUtil.h
 * @brief 정체성 규칙을 보는 테스트가 함께 쓰는 규칙 표입니다(엔진의 `AssetIdentityRules` 테스트와 개발 도구의 `AssetImportRules` 테스트). 프로젝트 규칙 파일을 읽지 않는다.
 */
#pragma once
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"

namespace sw
{
    /** @brief 모델 · 텍스처 · 팩 포함 음성의 세 줄을 든 규칙 표를 만듭니다. */
    struct AssetIdentityRulesTestUtil
    {
        static AssetIdentityRules makeRules()
        {
            AssetIdentityRules rules;
            rules._listSkipPattern    = { "*.md" };
            rules._listImportedFolder = {
                AssetImportedFolder{  "models", { ".glb", ".vrm" }, { ".mesh", ".material", ".animclip", ".skeleton.xml" },  true},
                AssetImportedFolder{"textures",         { ".png" },                                             { ".dds" }, false},
                AssetImportedFolder{   "voice", { ".wav", ".ogg" },                                     { ".visemes.xml" }, false, true},
            };
            rules._listImportedFolder[0]._listFormatFolder = { { ".material", "materials" }, { ".animclip", "animation" }, { ".skeleton.xml", "rigs" } };
            return rules;
        }
    };
} // namespace sw

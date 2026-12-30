/**
 * @file AssetRefSample.h
 * @brief 타입 있는 참조 칸의 샘플입니다(`TestAssetRef.cpp`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `AssetRef<T>` 의 대상 종류입니다. 등록하지 않는다 — 값은 정의의 접미사만 본다. */
    struct AssetRefSampleTarget
    {
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".reftarget.xml", AssetSuffixRole::Plain }
        };
        static constexpr AssetTypeDesc kAssetType{ "AssetRefSampleTarget", kArrAssetSuffix, 1, 0, {}, {} };
    };

    /** @brief 파일 말고 내장 이름도 받는 대상 종류입니다(메시의 `Cube` 와 같은 모양). */
    struct AssetRefSampleBuiltinTarget
    {
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".refshape", AssetSuffixRole::Plain }
        };
        static constexpr string_view  kArrBuiltinName[] = { "Box", "Ball" };
        static constexpr AssetTypeDesc kAssetType        = AssetTypeDesc{ "AssetRefSampleBuiltinTarget", kArrAssetSuffix, 1, 0, {}, {} }.withBuiltinNames( kArrBuiltinName );
    };

    /** @brief 파일 말고 실행 중에 만드는 자원의 경로도 받는 대상 종류입니다(텍스처의 `rendertarget/` 과 같은 모양). */
    struct AssetRefSampleRuntimeTarget
    {
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".reftexture", AssetSuffixRole::Plain }
        };
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc{ "AssetRefSampleRuntimeTarget", kArrAssetSuffix, 1, 0, {}, {} }.withRuntimePath( AssetTypeDesc::PathRule{ "refruntime/", {}, {} } );
    };

    /** @brief 접미사 없이 경로 규칙으로 가르는 종류입니다(엔진 설정 `ui_scale.xml` 과 같은 모양 — 게임 팩 카탈로그는 팩 매니페스트가 선언한다). */
    struct AssetRefSampleCatalog
    {
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeDataFile( "AssetRefSampleCatalog", AssetTypeDesc::PathRule{ "game/", {}, "/data/refsample.xml" }, {} );
    };

    REFLECT()
    struct AssetRefSample
    {
        REFLECT_BODY();

        PROPERTY()
        AssetRef<AssetRefSampleTarget> _reference;

        PROPERTY()
        vector<AssetRef<AssetRefSampleTarget>> _listReference;

        PROPERTY()
        AssetRef<AssetRefSampleBuiltinTarget> _builtin;

        PROPERTY()
        AssetRef<AssetRefSampleCatalog> _catalog;
    };

    /** @brief 참조 칸을 구조체 · 구조체 시퀀스 안에 품은 샘플입니다 — 에셋 경로 순회가 중첩 안으로 내려가는지 본다(`ComponentAssetPathUtil::forEachAssetPath`). */
    REFLECT()
    struct AssetRefSampleHolder
    {
        REFLECT_BODY();

        PROPERTY()
        AssetRefSample _inner;

        PROPERTY()
        vector<AssetRefSample> _listInner;

        PROPERTY()
        DataPath _dataPath;

        PROPERTY()
        vector<DataPath> _listDataPath;
    };
} // namespace sw

/**
 * @file MaterialGraphNodeLibrary.h
 * @brief 팩이 데이터로 더하는 머티리얼 그래프 노드 종류(`*.matnodes.xml`)와, 그것을 읽어 등록표(`MaterialGraphNodeRegistry`)에 올려 두는 `MaterialGraphNodeLibrary` 입니다.
 * @details 선언 글은 `SW_MATERIAL_GRAPH_NODE` 와 같은 문법이다(`docs/agents/Rendering.md "머티리얼 그래프"`). 쿠커가 올리는 모듈은 대상 · 매니페스트마다 달라, C++ 등록 대신 데이터로 둔다.
 *          Godot 은 프로젝트의 `VisualShaderNodeCustom` 스크립트를 훑어 노드를 더하고, 언리얼은 플러그인 모듈의 머티리얼 식 클래스로 더한다(기억에 의존).
 *          개발 전용이다. 팩은 이 파일을 담지 않는다(`Config/Engine/PackConfig.json`) — 런타임은 생성된 셰이더만 읽는다.
 * @code
 *     <MaterialGraphNodeLibraryDef formatVersion="0">
 *         <_listType>
 *             <MaterialGraphNodeTypeDef _name="HeightTint" _category="Hub" _inputs="Color:float3!|Height:float=0.5"
 *                                    _outputs="Out:float3=tintByHeight( $Color, $Height )" _include="guid:<wave_bands.hlsli 의 32자>" />
 *         </_listType>
 *     </MaterialGraphNodeLibraryDef>
 * @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class MaterialGraphNodeType;

    /** @brief 팩이 선언한 노드 종류 하나입니다. 글은 `MaterialGraphNodeType` 생성자의 인자와 같다. */
    REFLECT()
    struct SW_DEV_TOOLS_API MaterialGraphNodeTypeDef
    {
        REFLECT_BODY();

        PROPERTY( InheritKey, Tooltip = "Type name graphs write in _type; unique across the engine and every pack" )
        string _name{};
        PROPERTY( Tooltip = "Node menu group" )
        string _category{};
        PROPERTY( Meta = "NotLocalizable", Tooltip = "Input pins 'Name:type' with '!' for required or '=default', split by '|'" )
        string _inputs{};
        PROPERTY( Meta = "NotLocalizable", Tooltip = "Output pins 'Name:type=HLSL expression', split by '|'" )
        string _outputs{};
        PROPERTY( Meta = "NotLocalizable", Tooltip = "Settings 'Name:type=default', split by '|'" )
        string _settings{};
        PROPERTY( Tooltip = "Shader header (.hlsli under a shaders folder) whose functions the expressions call; pasted once into each material that uses the type" )
        DataPath _include{};
    };

    /** @brief 노드 종류 선언 파일 하나입니다(`*.matnodes.xml`). */
    REFLECT()
    struct SW_DEV_TOOLS_API MaterialGraphNodeLibraryDef : public ReflectedXMLAsset<MaterialGraphNodeLibraryDef>
    {
        REFLECT_BODY();
        static constexpr string_view kExtension        = ".matnodes.xml";
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 등록은 `MaterialGraphNodeLibrary.cpp` 의 `SW_ASSET_TYPE`. 판 0. */
        static constexpr AssetTypeDesc kAssetType{ "MaterialGraphNodeLibrary", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        PROPERTY( Name = "formatVersion", Required, Tooltip = "Schema version of the file" )
        uint32 _formatVersion{ 0 };
        PROPERTY( Tooltip = "Node types the file declares" )
        vector<MaterialGraphNodeTypeDef> _listType{};

        /** @brief 파일의 판이 지금 판인지 봅니다(읽기가 부른다). */
        void validate( ValidationContext& context ) const;
    };

    /**
     * @class MaterialGraphNodeLibrary
     * @brief 읽은 팩 노드 종류를 가진 동안 등록표에 올려 둡니다. 사라지면 내립니다. 그래프를 컴파일하는 쪽(셰이더 쿠킹 전 생성 · 편집기 창)이 그동안 하나를 든다.
     * @details 같은 파일의 같은 이름이 이미 올라 있으면(다른 소유자가 먼저 읽었다) 다시 올리지 않고 그것을 쓴다. 엔진이나 다른 파일과 겹치면 공용 겹침 오류로 거절한다(`DuplicateNamePolicy::Reject`).
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API MaterialGraphNodeLibrary
    {
    public:
        REFLECT_BODY( DevReflect );
        MaterialGraphNodeLibrary();
        ~MaterialGraphNodeLibrary();
        MaterialGraphNodeLibrary( const MaterialGraphNodeLibrary& )            = delete;
        MaterialGraphNodeLibrary& operator=( const MaterialGraphNodeLibrary& ) = delete;

        /** @brief `collectLibraryIDs` 다음에 `loadFiles` 입니다. */
        [[nodiscard]] bool loadAll( const AbsolutePath& contentRoot );
        /** @brief @p contentRoot 아래 선언 파일의 에셋 id 를 모읍니다. 콘텐츠 트리를 모두 훑어 느리고, 등록표를 만지지 않으므로 워커에서 불러도 됩니다. 훑기에 지면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool collectLibraryIDs( const AbsolutePath& contentRoot, vector<string>& outListAssetID );
        /** @brief 이 소유자가 올린 종류를 내리고 @p listAssetID 의 선언 파일을 읽어 올립니다(게임 스레드). 문제가 있는 파일 · 종류는 오류를 남기고 빼며, 하나라도 있으면 false 입니다. */
        [[nodiscard]] bool loadFiles( const vector<string>& listAssetID );

    private:
        /** @brief 선언 파일 하나(@p assetID)를 읽어 올립니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool loadFile( string_view assetID );
        /** @brief 읽은 선언 @p def 를 올립니다. @p sourceID 는 문제 글과 겹침 판정에 쓰는 파일 id 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool addTypes( const MaterialGraphNodeLibraryDef& def, string_view sourceID );

    public:
        struct Entry;

    private:
        PROPERTY( NoSave )
        vector<unique_ptr<Entry>> _listEntry;
    };
} // namespace sw

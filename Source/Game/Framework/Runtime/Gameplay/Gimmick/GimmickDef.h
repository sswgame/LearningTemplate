/**
 * @file GimmickDef.h
 * @brief 기믹의 정의(데이터)입니다. 노드(트리거, 연산자, 액추에이터이며 종류는 이름으로 지정), 매개변수, 배선을 담습니다.
 * @details 소스 엔진의 엔티티 입출력, 포탈 2 퍼즐 메이커, 마리오 메이커의 배선에 해당한다. 정의는 코드를 모르고, 종류 이름, 포트 이름,
 *          매개변수 이름의 뜻은 `GimmickNodeRegistry` 가 정한다. 회로를 만들 때(`Gimmick::populate`) 알 수 없는 이름은 모두 오류이다.
 *          XML 형식은 다음과 같다. 테스트와 도구에서 쓴다.
 * @code
 *     <Gimmick stepTime="0.0166667">
 *       <Node id="plate" type="PressurePlate" threshold="50"/>
 *       <Node id="hold" type="Pulse" seconds="3"/>
 *       <Node id="door" type="Door" openTime="0.5" openOffset="0 3 0"/>
 *       <Wire from="plate.OnPress" to="hold.In"/>
 *       <Wire from="hold.Out" to="door.Open"/>
 *     </Gimmick>
 * @endcode
 *          씬과 프리팹에서는 `GimmickComponent` 의 PROPERTY(노드와 배선 목록)가 같은 정의를 담는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/NamedText.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    /** @brief 회로 루트(`<Gimmick stepTime>`)의 칸입니다. 적지 않은 칸은 이 선언의 기본값이다(`XMLFields::readProperties`). */
    REFLECT()
    struct SW_GAME_API GimmickRootParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0001, Units = s )
        float32 _stepTime{ constant::time::kDefaultFixedStepSeconds };
    };

    class XMLCatalogRoot;
    class XMLDocument;
    class XMLNode;

    /** @brief 매개변수 하나입니다. 이름과 적힌 문자열을 그대로 담으며, 숫자, 벡터, 이름으로 해석하는 것은 노드 종류가 정합니다. */
    REFLECT()
    struct SW_GAME_API GimmickParamDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _name{};
        PROPERTY()
        string _text{};
    };

    /** @brief `<Node>` 의 칸입니다. id · type 말고는 모두 노드 종류의 매개변수입니다. */
    REFLECT()
    struct SW_GAME_API GimmickNodeParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        hashed_string _type{};
        PROPERTY()
        ExtraAttributeList<GimmickParamDef> _listParam{};
    };

    /** @brief 노드 하나입니다. 회로 안에서 유일한 id, 종류 이름, 매개변수를 담습니다. */
    REFLECT( DevReflect )
    struct SW_GAME_API GimmickNodeDef
    {
        REFLECT_BODY( DevReflect );
        hashed_string           _id{};
        hashed_string           _type{};
        vector<GimmickParamDef> _listParam{};

        /** @brief 매개변수 문자열입니다. 없으면 nullptr 입니다. */
        const string* findParam( const hashed_string& name ) const;
        /**
         * @brief 씬 · 프리팹이 적는 매개변수 글(`GimmickNodeDesc::_params`, "name=value; name=value")을 읽어 `setParam` 합니다. 값에는 공백이 들어갈 수 있고("0 3 0"), `;` 가 든 값은 따옴표로 싸며 여기서 푼다.
         * @param outListBadPair 이름=값 꼴이 아니거나 따옴표가 깨진 조각을 더한다(@p text 를 가리킨다). 알리는 것은 출처를 아는 호출자다.
         */
        void applyParamsText( string_view text, vector<string_view>& outListBadPair );

    private:
        /** @brief 매개변수를 추가하거나(새 이름) 바꿉니다. */
        FUNCTION( TestCallable )
        void setParam( const hashed_string& name, string_view text );
    };

    /** @brief 배선 하나입니다. `from` 노드의 출력 포트에서 `to` 노드의 입력 포트로 이어집니다. `_bInvert` 가 켜져 있으면 값을 뒤집어서 넣습니다. */
    struct GimmickWireDef
    {
        hashed_string _fromNode{};
        hashed_string _fromPort{};
        hashed_string _toNode{};
        hashed_string _toPort{};
        uint8         _bInvert{ SW_FALSE };
    };

    /**
     * @class GimmickDef
     * @brief 노드와 배선의 목록입니다. 같은 입력 포트로 들어오는 배선이 여럿이면 OR 입니다.
     */
    class SW_GAME_API GimmickDef
    {
        friend struct AssetTypeLoader;

    public:
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<GimmickDef>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".circuit.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `GimmickDef.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "GimmickDef", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        /** @brief XML 텍스트를 읽습니다. 테스트와 에디터에서 씁니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName = {} );
        /** @brief 다른 데이터 안에 든 `<Gimmick>` 원소를 빈 정의에 읽습니다(던전 카탈로그의 장치 회로). 형식이 깨졌으면 false 이고 이름의 뜻은 `Gimmick::validate` 가 봅니다. */
        [[nodiscard]] bool load( const XMLNode& element, ValidationContext& context );

        /** @brief 노드를 추가하고 그 인덱스를 반환합니다. */
        GimmickNodeDef& addNode( const hashed_string& id, const hashed_string& type );
        /** @brief "node.port" 형식의 문자열 두 개로 배선을 추가합니다. 점이 없으면 false 를 반환하고 추가하지 않습니다. */
        [[nodiscard]] bool addWire( string_view from, string_view to, bool bInvert = false );
        void               clear();

        /** @brief "node.port" 를 노드와 포트로 나눕니다. 점이 없거나 한쪽이 비어 있으면 false 입니다. */
        [[nodiscard]] static bool splitPortReference( string_view text, hashed_string& outNode, hashed_string& outPort );

        const GimmickNodeDef*         findNode( const hashed_string& id ) const;
        const vector<GimmickNodeDef>& getNodes() const { return _listNode; }
        const vector<GimmickWireDef>& getWires() const { return _listWire; }
        float32                       getStepTime() const { return _stepTime; }
        void                          setStepTime( float32 stepTime ) { _stepTime = stepTime; }
        const string&                 getSourceName() const { return _sourceName; }
        /** @brief 오류 글 머리에 쓰는 원본 이름입니다(없으면 `<gimmick>`). */
        string describeSource() const;
        /** @brief 오류 글 머리에 쓰는 노드 설명입니다(원본 이름 · 노드 id · 종류). */
        string describeNode( const GimmickNodeDef& node ) const;
        void   setSourceName( string_view sourceName ) { _sourceName = string( sourceName ); }

    private:
        /**
         * @brief 에셋 경로의 `<Gimmick>` 를 읽습니다. 형식이 깨졌으면 false 입니다. 이름의 뜻은 `Gimmick::populate` 가 검사합니다.
         * @details 종류의 로더(공유 캐시)만 부른다 — 쓰는 쪽은 `SharedAssetCache<GimmickDef>::load` 로 한 벌을 쥐고 회로 실행 상태(`Gimmick`)는 자기가 짓는다.
         */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 문서 하나의 루트를 읽고 출처 이름을 문맥의 것으로 둡니다(에셋 · 글 입구가 `XMLReadUtil` 의 읽기로 넘긴다). */
        [[nodiscard]] bool loadDocument( const XMLDocument& document, const XMLNode& root, ValidationContext& context );
        [[nodiscard]] bool loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        [[nodiscard]] bool loadNode( const XMLNode& element, ValidationContext& context );
        [[nodiscard]] bool loadWire( const XMLNode& element, ValidationContext& context );

    private:
        vector<GimmickNodeDef> _listNode{};
        vector<GimmickWireDef> _listWire{};
        string                 _sourceName{};
        float32                _stepTime{ constant::time::kDefaultFixedStepSeconds };
    };

    /**
     * @brief 기믹 정의를 경로마다 한 벌 나눠 줍니다("GimmickDef", 인스턴스화는 `GimmickDef.cpp`). 제자리에서 다시 읽습니다.
     * @details 회로(`Gimmick::populate`)는 정의에서 노드 · 배선 상태를 지어 자기가 든다 — 같은 회로를 여러 오브젝트가 써도 정의는 한 벌이다.
     */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, GimmickDef );
} // namespace sw

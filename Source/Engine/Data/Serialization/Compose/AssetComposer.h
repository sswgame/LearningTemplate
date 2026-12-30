/**
 * @file AssetComposer.h
 * @brief 에셋 글을 읽기 전에 합치는 한 길입니다. 모든 읽는 쪽(`DataDocumentUtil::parseData` · `ReflectedXMLFile` · `Material` · 프리팹 머리 · 팩 쿠커)이 이 함수를 지납니다.
 * @details 단계는 부모(`_base`) → 조건(`_when`) → 덮어쓰기 층입니다(`docs/agents/DataInheritance.md` 조건 절). 읽는 쪽은 단계를 모른다 — 펼친 글만 받는다.
 *          언리얼은 Device Profile · 팩 우선순위 · CDO 가 저마다의 길로 값을 얹고, Godot 은 기능 태그와 씬 상속이 따로다(기억에 의존). 여기는 차이를 얹는 일이 글 수준에서 한 함수를 지나므로
 *          읽는 코드가 변형을 모르고, 쿠킹본과 런타임이 같은 결과를 본다.
 *
 *          - 조건(`<_when _if="식" 칸="값"/>`): 원소 안에 적어 그 원소의 속성을 바꾸거나(`칸="값"`) 그 원소를 뺀다(`_op="Remove"`). 한 원소의 조건은 적힌 차례로 얹는다.
 *            조건이 고치는 것은 자기를 품은 원소 하나뿐이라 합치기 규칙(열쇠 · 스키마)이 필요 없다 — 쿠커 · 개발 실행 · 배포 런타임이 형식을 몰라도 같은 답을 낸다.
 *            조건부로 더하는 원소는 "원소를 적고 반대 조건으로 뺀다" 로 쓴다. 팩 쿠킹은 쿠킹 축 조건만 풀고(`AssetTagTiming::Cook`), 한 원소에서 로드 축 조건이 나온 뒤의 조건은
 *            차례를 지키려 함께 남긴다. 런타임은 남은 조건을 모두 푼다(쿠킹 축 값은 런타임도 같은 값을 든다 — 엔진 기동이 넣는다).
 *          - 덮어쓰기 층(`AssetComposition::setLayers`): 에셋 id 로 읽을 때(`AssetComposer::withAsset`)만 얹는다. 층 파일 `<뿌리>/<id>` 는 루트 `_base` 에 원본을 적은 차이이고,
 *            합치기 규칙은 읽는 쪽의 형식에서 온다(리플렉션 · 손 규칙 · 합치기 함수 · 카탈로그 표). 팩 쿠킹은 층을 펼치지 않는다 — 공용 도메인 팩(`common` · `engine`)은 게임마다 같아야 한다.
 *
 *          규칙의 출처는 문서 루트 이름입니다: 카탈로그 표(`Content/engine/resource/settings/data_catalog_inheritance.xml`) → 손 형식의 스키마 함수 · 합치기 함수(`SW_DATA_INHERITANCE_SCHEMA`) → 리플렉션 형식(선언에서 만든 표, `DataInheritanceSchema::findDeclared`). 어느 규칙이든 결과는 부모 없는 글입니다.
 *          팩 쿠킹은 게임 모듈을 올리기 전에 돕니다(`HeadlessSubsystem::runCookTask`). 쿠커는 대상마다 지어진 형식도 다릅니다(서버는 Renderer 가 없다). 그래서 쿠커는 리플렉션 대신 빌드가 선언에서 만든 표를 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

namespace sw
{
    enum class AssetTagTiming : uint8;

    class AssetTagSet;

    struct TypeInfo;

    /**
     * @struct AssetComposer
     * @brief 합치기의 입구입니다. 읽는 쪽이 자기 형식의 규칙을 고른 값(`for…`)이고, 그 값으로 합칩니다(`compose`). 합친 사본을 되쓰는 일은 `AssetSaveUtil` 이다. 조건 단계의 태그는 엔진 값(코어 범위의 콘텐츠 루트가 든 `AssetTags`)이고,
     *        미리보기 문맥만 몇 축을 바꿔 끼웁니다(`withTagOverride`).
     */
    struct SW_API AssetComposer
    {
        /** @brief 부모 단계가 규칙을 찾아 합치는 법 하나입니다(.cpp). 문맥을 더하면 줄 하나와 그 줄을 고르는 `for…` 함수를 둡니다. */
        struct ParentRule;

        const ParentRule*                   _pParentRule{ nullptr }; ///< `for…` 함수가 고른다
        DataInheritance::MakeSchemaFunction _pfnMakeSchema{};        ///< `forSchema` 의 규칙
        const TypeInfo*                     _pTypeInfo{};            ///< `forType` 의 형식
        DataInheritance::MergeFunction      _pfnMerge{};             ///< `forMerge` 의 함수
        DataInheritanceSource*              _pSource{};              ///< `forPackCook` 이 부모를 읽는 곳. 나머지는 에셋이다
        AssetID                             _assetID;                ///< 에셋 id 로 읽을 때의 id(`withAsset`). 덮어쓰기 층 · 다시 읽기 기록 · 접속 대조가 쓴다. 비면 글 읽기다
        const AssetTagSet*                  _pTagOverride{};         ///< 엔진 태그에서 바꿔 끼울 축(`withTagOverride`, 부르는 쪽이 합치는 동안 든다). nullptr 이면 엔진 태그 그대로다

        /** @brief 이 문맥으로 에셋 @p assetID 를 읽습니다 — 덮어쓰기 층을 얹고, 로드 축 조건에 기댄 결과를 기록합니다(`AssetComposition`). 팩 쿠킹 문맥에는 쓰지 않습니다. */
        [[nodiscard]] AssetComposer withAsset( const AssetID& assetID ) const;
        /**
         * @brief 이 문맥의 조건 단계가 엔진 태그에 @p overrideTags 의 축을 바꿔 끼워 풉니다(에디터 UI 미리보기의 기기 견본 — `screen` · `orientation`). 빈 집합이면 이 문맥 그대로입니다.
         * @details 바꿔 끼운 합성은 다시 읽기 기록(`AssetComposition`)에 적지 않는다 — 기록은 엔진 태그로 읽은 에셋의 것이고 접속 대조 해시도 그 결과다.
         *          언리얼 위젯 디자이너의 미리보기 기기 · Godot 에디터의 기능 태그 덮기처럼 엔진 값을 건드리지 않고 한 문맥만 바꾼다(기억).
         *          @p overrideTags 는 합치기가 끝날 때까지 살아 있어야 한다(포인터로 든다). 팩 쿠킹 문맥에는 쓰지 않습니다.
         */
        [[nodiscard]] AssetComposer withTagOverride( const AssetTagSet& overrideTags ) const;

        /** @brief 범용 데이터 읽기입니다(`DataDocumentUtil::parseData`). 프리팹처럼 자기 입구가 부모를 합치는 형식도 머리는 이 길을 지납니다. */
        [[nodiscard]] static AssetComposer forDocument();
        /** @brief 손으로 읽는 XML 형식의 읽기입니다. */
        [[nodiscard]] static AssetComposer forSchema( DataInheritance::MakeSchemaFunction pfnMakeSchema );
        /** @brief 리플렉션 형식의 읽기입니다. */
        [[nodiscard]] static AssetComposer forType( const TypeInfo& typeInfo );
        /** @brief 칸 규칙으로 풀리지 않는 형식의 읽기입니다(`SW_DATA_INHERITANCE_SCHEMA`). */
        [[nodiscard]] static AssetComposer forMerge( DataInheritance::MergeFunction pfnMerge );
        /** @brief 팩 쿠킹입니다. 부모는 @p source 로 읽고 그 읽기가 쿠킹 작업의 입력이 됩니다. */
        [[nodiscard]] static AssetComposer forPackCook( DataInheritanceSource& source );

        /**
         * @brief @p text 에 얹을 차이가 있으면 합쳐 @p outText 에 쓰고 @p outbComposed 를 true 로 둡니다. 없으면 글 검색 한 번으로 끝나고 @p outbComposed 는 false 입니다(읽는 쪽은 @p text 를 그대로 읽는다).
         * @param id 오류에 적는 이름입니다(대개 에셋 id).
         * @return 합치다 실패하면 오류를 남기고 false 입니다. 부모 없이 자식 칸만으로 읽지 않습니다.
         */
        [[nodiscard]] bool compose( string_view text, string_view id, string& outText, bool& outbComposed ) const;

        /**
         * @brief 조건 단계 하나입니다(`compose` 가 부른다). @p tags 로 `_when` 을 풀어 @p outText 에 쓰고, 바뀐 것이 있으면 @p outbChanged 가 true 입니다.
         * @param resolvedTiming `Cook` 이면 쿠킹 축 조건만 풀고 나머지는 남깁니다(팩 쿠킹). `Load` 면 모두 풉니다.
         * @param inoutListLoadTag 푼 조건과 남긴 조건이 묻는 로드 축 태그를 더합니다(겹치지 않게).
         * @return 조건 원소가 틀렸으면(식 · 모르는 축 · 자식 원소 · 루트 빼기) 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool tryResolveConditions( string_view text, string_view id, AssetTagTiming resolvedTiming, const AssetTagSet& tags, string& outText, bool& outbChanged,
                                                        vector<string>& inoutListLoadTag );

        /**
         * @brief 층 글 @p layerText(조건을 푼 것)를 에셋 @p assetID 의 합친 글 @p inoutText 위에 얹습니다. 층은 루트 `_base` 에 그 에셋(id 나 GUID 참조)을 적어야 합니다.
         * @details 읽기의 층 단계와 팩 쿠킹의 층 검사(`PackCooker`)가 같은 함수를 쓴다. 합치기 규칙은 이 문맥의 형식에서 온다(카탈로그 표 문맥은 표를 읽는다).
         * @return 층의 `_base` 가 없거나 @p assetID 가 아니거나, XML 이 아니거나, 합치지 못하면 오류를 남기고 false 입니다(@p inoutText 는 그대로).
         */
        [[nodiscard]] bool mergeLayer( string_view layerText, string_view layerID, string_view assetID, string& inoutText ) const;
    };
} // namespace sw

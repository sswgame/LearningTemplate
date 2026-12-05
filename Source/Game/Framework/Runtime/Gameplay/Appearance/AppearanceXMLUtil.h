/**
 * @file AppearanceXMLUtil.h
 * @brief 외형 데이터 XML 의 공통 읽기 함수입니다. 알 수 없는 속성과 원소는 오류로 처리하고, 이름 목록, 소켓 배치, 태그를 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Serialization/XML/XMLFields.h"

#include "Game/Framework/GameFrameworkExports.h"

namespace sw
{
    struct AppearancePlacement;

    class ValidationContext;
    class TagContainer;
    class XMLNode;
    struct TypeInfo;
    enum class Requirement : uint8;

    /**
     * @struct AppearanceXMLUtil
     * @brief 외형 카탈로그들이 함께 쓰는 XML 읽기 함수입니다. 사람이 고치는 데이터이므로 알 수 없는 이름은 모두 오류입니다. 철자를 틀린 속성이 조용히 기본값으로 처리되는 것을 막기 위해서입니다.
     */
    struct SW_GAME_API AppearanceXMLUtil
    {
        /**
         * @brief 원소 @p node 의 속성을 리플렉션 칸 구조체 하나로 읽습니다(`XMLFields::readProperties`). 오류(모르는 속성 · 필수 · 값 · 범위)는 @p context 에 쌓인다.
         * @details 외형 카탈로그는 오류를 모았다가 로드 끝에 한꺼번에 낸다 — 캐릭터 데이터 읽개(`CharacterDataReader::readProperties`)와 같은 길이다.
         *          @p listHandRead 의 속성(이름 목록 · 배치처럼 칸 하나로 담지 않는 값)은 부르는 쪽이 따로 읽는다.
         *          적지 않은 칸은 `TDef{}` 의 값이다. 지금 값을 지켜야 하는 곳은 `overlayProperties` 다(`XMLFields` 와 같은 둘).
         * @return 새 `TDef{}` 에 읽은 값과, 오류가 하나도 없었는지입니다(`PropertyReadResult`).
         */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readProperties( const XMLNode& node, ValidationContext& context, string_view sourceName,
                                                                      std::initializer_list<string_view> listHandRead = {} )
        {
            PropertyReadResult<TDef> result{};
            result._bValid = readAttributes( node, &result._value, *TDef::StaticType(), context, sourceName, listHandRead );
            return result;
        }
        /** @brief `readProperties` 와 같되 적지 않은 칸은 @p inoutDef 의 지금 값을 둡니다(`XMLFields::overlayProperties`). */
        template <typename TDef>
        static bool overlayProperties( const XMLNode& node, TDef& inoutDef, ValidationContext& context, string_view sourceName, std::initializer_list<string_view> listHandRead = {} )
        {
            return readAttributes( node, &inoutDef, *TDef::StaticType(), context, sourceName, listHandRead );
        }
        /** @brief 두 읽기의 몸통입니다. 적지 않은 칸은 @p pInstance 의 지금 값을 둔다(새로 읽기는 새 인스턴스를 넘긴다). */
        static bool readAttributes( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, ValidationContext& context, string_view sourceName,
                                    std::initializer_list<string_view> listHandRead );
        /** @brief 테이블에 없는 속성마다 오류를 추가합니다. 모두 아는 속성이면 true 입니다. */
        template <size_t Count>
        static bool reportUnknownAttributes( const XMLNode& node, const utf8* const ( &arrKnown )[Count], ValidationContext& context, string_view sourceName )
        {
            return reportUnknownAttributes( node, arrKnown, static_cast<uint32>( Count ), context, sourceName );
        }
        static bool reportUnknownAttributes( const XMLNode& node, const utf8* const* ppKnownName, uint32 knownCount, ValidationContext& context, string_view sourceName );

        /**
         * @brief 속성 하나를 공용 읽기(`XMLReadUtil::readAttribute`)로 읽습니다. 없을 때 · 깨졌을 때의 규칙은 공용 읽기와 같고, 오류 글 머리에 @p sourceName 을 답니다.
         * @details 외형 문맥 하나가 여러 파일을 모으므로 글마다 파일 이름이 있어야 한다. 오류는 @p context 에 남아 로드가 실패하므로 결과를 돌려주지 않는다.
         *          이름(`hashed_string`)은 비었거나 글 `none` 이면 오류이고 값은 그대로다. 걸러 넣지 않는 것은 부르는 쪽 몫이다(`name.empty()`).
         *          `float3` · `float4` 는 정확히 세 · 네 실수다(모자란 성분을 메우지 않는다).
         */
        static void readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, hashed_string& inoutValue, ValidationContext& context, string_view sourceName );
        static void readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, float3& inoutValue, ValidationContext& context, string_view sourceName );
        static void readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, float4& inoutValue, ValidationContext& context, string_view sourceName );
        /** @brief 숫자 속성을 [@p minValue, @p maxValue] 안에서 읽습니다(`XMLNode::readAttributeInRange` — 범위 밖은 자르지 않고 오류). 오류 글 머리는 `readAttribute` 와 같습니다. */
        static void readAttributeInRange( const XMLNode& node, const utf8* pAttribute, Requirement requirement, float32 minValue, float32 maxValue, float32& inoutValue,
                                          ValidationContext& context, string_view sourceName );
        static void readAttributeInRange( const XMLNode& node, const utf8* pAttribute, Requirement requirement, int32 minValue, int32 maxValue, int32& inoutValue,
                                          ValidationContext& context, string_view sourceName );
        /** @brief 쉼표나 세미콜론으로 나뉜 이름 목록을 읽어 @p outListName 에 추가합니다. */
        static void readNameList( const XMLNode& node, const utf8* pAttribute, vector<hashed_string>& outListName, ValidationContext& context );
        /**
         * @brief 반드시 적는 셰이더 파라미터 값을 "x", "x y", "x y z", "x y z w" 중 하나로 읽습니다. 모자란 성분은 0 이다.
         * @details 파라미터가 스칼라인지 색인지는 읽는 때 알 수 없어 1~4 개를 받는다. 없거나 숫자가 아닌 토큰이 있거나 다섯 개 이상이면 @p context 에 오류를 더한다.
         */
        static void readShaderValue( const XMLNode& node, const utf8* pAttribute, float4& outValue, ValidationContext& context, string_view sourceName );
        /** @brief @p pSocketAttribute 의 소켓 후보 목록과 `offset`, `rotation` 을 읽습니다. 적지 않은 `offset` · `rotation` 은 0 이고, 틀리게 적으면 @p context 에 오류를 더합니다. */
        static void readPlacement( const XMLNode& node, const utf8* pSocketAttribute, AppearancePlacement& outPlacement, ValidationContext& context, string_view sourceName );
        /** @brief 태그 등록 표의 태그 @p name 입니다. 선언되지 않았으면 @p context 에 오류(`Appearance.TagUndeclared`)를 더하고 비었습니다. */
        [[nodiscard]] static optional<TagID> findTag( string_view name, ValidationContext& context, string_view sourceName );
        /** @brief 쉼표로 나뉜 계층 태그를 추가합니다(`Helmet.FullFace, Armor.Heavy`). 선언되지 않은 태그는 `findTag` 처럼 오류입니다. */
        static void readTags( const XMLNode& node, const utf8* pAttribute, TagContainer& outTags, ValidationContext& context, string_view sourceName );
    };
} // namespace sw

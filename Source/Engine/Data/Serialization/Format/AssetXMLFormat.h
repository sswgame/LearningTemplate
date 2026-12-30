/**
 * @file AssetXMLFormat.h
 * @brief XML 에셋 스키마 판(`formatVersion`)의 정확 일치 검사와 판 올림입니다.
 * @details 판은 루트 속성 `formatVersion` 에 적습니다(XML 선언이 아닙니다). 스키마가 깨지면 그 종류의 정의(`AssetTypeDesc::_formatVersion`)를 올리고,
 *          옛 판을 한 판 올리는 순수 함수를 `FormatUpgradeStep::makeAssetXML` 로 등록한다(`FormatUpgradeStep.h`). 읽기가 옛 판을 현재 판까지 올리고, 빠진 단계 · 새 판은 오류로 멈춘다.
 *          XML 노드와 판 올림 사슬을 읽어 직렬화 층에 둔다. 언리얼도 패키지 판(`FCustomVersion`)을 Core/Serialization 에 두고, 콘텐츠 경로 층은 판을 모른다.
 */
#pragma once
#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

namespace sw
{
    class XMLNode;

    /**
     * @brief XML 에셋 머리의 속성 이름과, 판(`formatVersion`) 읽기 · 쓰기와 정확 일치 검사입니다. 상태가 없어 서비스 없이 부를 수 있습니다.
     * @details 옛 판은 등록된 판 올림 사슬(`FormatUpgradeStep::makeAssetXML`)로 현재 판까지 올린다. 사슬이 끊기거나 새 판이면 거절한다.
     */
    class SW_API AssetXMLFormat
    {
    public:
        static constexpr const utf8* kXMLAttributeName = "formatVersion";
        /** @brief 데이터 상속의 부모 참조를 적는 속성입니다(`guid:<32자>` — `DataInheritance::resolveBaseText`). 상속을 펼치지 않는 읽기도 머리의 이름으로 알아야 해서 그 아래 층에 둔다. */
        static constexpr const utf8* kBaseAttribute = "_base";
        /** @brief 루트의 formatVersion 을 읽습니다. 칸이 없으면 비어 있고(첫 판 0 과 다르다 — 거절된다), 읽지 못하거나 담기지 않으면 가장 큰 판입니다(새 판으로 거절된다). */
        static optional<AssetFormatVersion> readXMLVersion( XMLNode root );
        /** @brief 루트에 formatVersion 을 씁니다. */
        static void writeXMLVersion( XMLNode root, AssetFormatVersion version );

        /**
         * @brief 루트를 @p type 의 현재 판(`AssetTypeDesc::_formatVersion`)으로 맞춥니다. 같은 판이면 그대로 true, 옛 판이면 판 올림 사슬로 제자리에서 고치고 판을 적은 뒤 true 입니다.
         * @details 판 칸이 없는 글 · 새 판 · 읽을 수 없는 값 · 빠진 단계 · 실패한 단계는 파일 종류와 두 판을 적어 오류를 알리고 false 입니다(고치다 만 글은 쓰지 않는다).
         */
        [[nodiscard]] static bool upgradeToCurrentXMLVersion( const AssetTypeDesc& type, XMLNode root );
    };
} // namespace sw

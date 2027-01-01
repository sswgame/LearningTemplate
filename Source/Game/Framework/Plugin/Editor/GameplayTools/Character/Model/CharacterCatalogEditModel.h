/**
 * @file CharacterCatalogEditModel.h
 * @brief 캐릭터 카탈로그(`*.characters.xml`)의 편집 모델 — 캐릭터마다 이 항목이 적은 `<Scale>` · `<Equipment>` 와 물려받은 것, 씨앗으로 굴린 개체, 더하기 · 빼기. ImGui 를 모릅니다.
 * @details 값은 런타임 카탈로그(`CharacterCatalog`)가 상속을 펼쳐 읽은 것이고 문서의 원소와는 id 로 짝짓는다. 틀(`_abstract`)과 조건이 뺀 항목은 행이 없다(표 편집기에서 고친다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Runtime/Gameplay/Character/CharacterCatalog.h"

namespace sw::editor
{
    /**
     * @class CharacterCatalogEditModel
     * @brief 파일 머리말 참고.
     */
    class CharacterCatalogEditModel final : public CatalogRuntimeEditModel<CharacterCatalog>
    {
    public:
        /** @brief 캐릭터 하나의 화면 행입니다. */
        struct Row
        {
            hashed_string           _id{};
            string                  _base{};                 ///< 부모 항목(`_base`). 비면 없다
            vector<optional<int32>> _listEquipmentElement{}; ///< 정의의 `_listEquipment` 와 같은 번호. 비면 이 항목이 적지 않은(물려받은) 줄
            // 미리 보기는 `getPreviewSeed` 로 굴린 개체를 값으로 든다 — View 는 기록 형식(`CharacterRecord` 는 컴포넌트 헤더를 끌어온다)을 보지 않는다
            vector<CharacterEquipmentDef> _listPreviewEquipment{};
            optional<float32>             _previewScale{}; ///< 굴리지 못하면 비어 있다
            optional<int32>               _scaleElement{}; ///< `<Scale>` 원소. 비면 물려받았거나 기본값
            int32                         _element{ 0 };   ///< `<Character>` 원소 번호
        };

        explicit CharacterCatalogEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        const vector<Row>& getCharacterRows() const { return _listCharacter; }
        /** @brief 행 @p row 의 런타임 정의입니다. 없는 행이면 nullptr 입니다. 다음 편집까지 유효합니다. */
        const CharacterDef* findDef( uint32 row ) const;

        /** @brief 행 @p row 를 새 id(`<id>_copy`)로 바로 뒤에 복사합니다. */
        [[nodiscard]] bool addCharacter( uint32 row );
        /** @brief 행 @p row 의 캐릭터를 뺍니다. 다른 항목의 `_base` 면 로더가 거절합니다. */
        [[nodiscard]] bool removeCharacter( uint32 row );
        /** @brief 행 @p row 가 적지 않은 `<Scale>` 을 지금 값으로 적습니다. */
        [[nodiscard]] bool overrideScale( uint32 row );
        /** @brief 행 @p row 가 물려받은 @p index 번째 장비 줄을 이 항목에 적습니다(칸 이름만 — 나머지는 부모 것을 합친다). */
        [[nodiscard]] bool overrideEquipment( uint32 row, uint32 index );
        /** @brief 캐릭터가 적은 자식 원소(`<Scale>` · `<Equipment>`)를 뺍니다. 부모가 있으면 부모 값으로 돌아갑니다. */
        [[nodiscard]] bool removeChild( int32 element ) { return removeElement( element ); }

        uint32 getPreviewSeed() const { return _previewSeed; }
        /** @brief 다음 씨앗으로 모든 행의 개체를 다시 굴립니다. */
        void reroll();

    private:
        void rebuildRows() override;

    private:
        vector<Row> _listCharacter; ///< 문서 순서
        uint32      _previewSeed;   ///< 0 이 아니다(`CharacterRecord::tryRoll`)
    };
} // namespace sw::editor

/**
 * @file UserAppearancePresetStore.h
 * @brief 플레이어가 저장한 외형 프리셋입니다. 이름 붙은 슬롯, 즐겨찾기, 썸네일 슬롯, 부분 프리셋을 세이브에 싣습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/FormatDesc.h"

#include "Game/Framework/Runtime/Base/Save/SaveGame.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AppearanceDatabase;
    class ValidationContext;

    /**
     * @brief 플레이어 프리셋 하나입니다(`UserAppearancePresetFile` 의 원소). 내용은 공유 코드(`AppearanceSelection`) 한 줄이며, 부분 프리셋이면 그 카테고리만 담습니다.
     * @details 코드가 정본이고 선택은 쓸 때 푼다(`UserAppearancePresetStore::decodePreset`). 읽으며 풀어 두고 쓸 때 다시 담으면 지금 콘텐츠가 모르는 것(더 새 스키마 판, 아직 읽지 않은
     *          외형 데이터)이 다른 프리셋을 저장하는 순간 사라진다.
     */
    REFLECT()
    struct SW_GAME_API UserAppearancePresetRecord
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name; ///< 플레이어가 적은 이름

        PROPERTY( Required )
        string _code; ///< 선택의 공유 코드

        PROPERTY()
        string _thumbnailSlot; ///< 미리보기 이미지(PNG)를 둔 로컬 저장소 슬롯 이름

        PROPERTY()
        bool _bFavorite{ false }; ///< 즐겨찾기
    };
} // namespace sw

namespace sw
{
    /** @brief 외형 프리셋 세이브 본문(JSON)입니다. 판(`_formatVersion`)이 `UserAppearancePresetStore::kFormat` 의 판이 아니면 읽지 않습니다. */
    REFLECT()
    struct SW_GAME_API UserAppearancePresetFile
    {
        REFLECT_BODY();

        PROPERTY( Required )
        int32 _formatVersion{ 0 }; ///< 세이브 판

        PROPERTY()
        vector<UserAppearancePresetRecord> _listPreset; ///< 저장한 순서의 프리셋

        /** @brief 같은 이름의 프리셋 둘과 빈 이름을 거절합니다 — 이름으로 찾으므로 뒤 것은 고르거나 지울 수 없다(`ConfigSubsystem::readConfigJSON` 이 부른다). */
        void validate( ValidationContext& context ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @class UserAppearancePresetStore
     * @brief 플레이어 프리셋 목록을 리플렉션 JSON(`UserAppearancePresetFile`)으로 읽고 씁니다. 로컬 저장 슬롯의 본문에 해당합니다. 프리셋 내용은 공유 코드(`AppearanceSelection`) 한 줄로 싣습니다.
     *        세이브와 공유가 같은 코드이고 콘텐츠가 바뀌어도 읽힙니다. 펼칠 때 `AppearanceSelection::applySelection` 이 지워진 것을 보고합니다.
     * @details 현재 판이 아닌 파일은 읽지 않는다. 이 콘텐츠가 풀지 못하는 코드도 목록에 남고 그대로 다시 써진다(`decodePreset` 만 까닭과 함께 실패한다).
     */
    class SW_GAME_API UserAppearancePresetStore : public SaveGame
    {
    public:
        static constexpr FormatDesc kFormat{ "UAPP" };

        UserAppearancePresetStore();

        /** @brief 이름 슬롯에 저장합니다. 같은 이름이 있으면 내용만 바꾸고, 즐겨찾기와 썸네일은 그대로 둡니다. 다듬은 이름이 비면 false 입니다. */
        [[nodiscard]] bool savePreset( string_view name, const AppearanceSelection& selection, const AppearanceDatabase& database );
        /** @brief 프리셋 @p name 의 내용을 지금 콘텐츠로 풉니다. 이름이 없거나 코드를 풀지 못하면(더 새 스키마 판 · 망가진 코드) 까닭입니다 — 프리셋은 그대로 남습니다. */
        [[nodiscard]] expected<void> decodePreset( string_view name, const AppearanceDatabase& database, AppearanceSelection& outSelection ) const;
        [[nodiscard]] bool           removePreset( string_view name );
        /** @brief 이름을 바꿉니다. 새 이름이 이미 있으면 false 입니다. */
        [[nodiscard]] bool renamePreset( string_view fromName, string_view toName );
        [[nodiscard]] bool setFavorite( string_view name, bool bFavorite );
        [[nodiscard]] bool setThumbnailSlot( string_view name, string_view thumbnailSlot );
        void               clear() { _listPreset.clear(); }

        const UserAppearancePresetRecord*         findPresetByName( string_view name ) const;
        const vector<UserAppearancePresetRecord>& getPresets() const { return _listPreset; }
        /** @brief 즐겨찾기만 저장한 순서대로 모읍니다. */
        void collectFavorites( vector<const UserAppearancePresetRecord*>& outListPreset ) const;

        [[nodiscard]] const FormatDesc& getFormat() const override { return kFormat; }
        [[nodiscard]] bool              writeBytes( vector<uint8>& outBytes ) const override;
        [[nodiscard]] bool              readBytes( const uint8* pData, size_t size ) override;
        /** @brief 프리셋 파일 글을 만듭니다. 이름 · 코드에 잘못된 UTF-8 이 있으면 오류입니다(`JSONSerializer::serialize`). */
        [[nodiscard]] expected<string> saveToText() const;
        /** @brief 텍스트에서 읽습니다. JSON 이 아니거나 판이 지금과 다르면 false 이고 목록은 그대로입니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view text );

    private:
        UserAppearancePresetRecord* findMutablePreset( string_view name );

    private:
        vector<UserAppearancePresetRecord> _listPreset;
    };
} // namespace sw

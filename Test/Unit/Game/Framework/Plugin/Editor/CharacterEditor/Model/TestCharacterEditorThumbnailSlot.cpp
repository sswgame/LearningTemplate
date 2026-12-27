#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/CharacterEditorStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/UserAppearancePresetStore.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCharacterEditorThumbnailSlot )

// CharacterEditorThumbnailSlotTest — 썸네일 슬롯은 이름에서 만들지 않고 번호로 준다: 대소문자 · 규칙 밖 글자만 다른 두 프리셋도 슬롯을 나누지 않고, 이미 든 슬롯은 그대로 쓴다.

using namespace sw;
using namespace sw::editor;

/** @brief [CharacterEditorThumbnailSlotTest] 이름이 겹쳐 보이는 두 프리셋(대소문자만 다르다)이 다른 슬롯을 받는다 */
SW_TEST_CASE( CharacterEditorThumbnailSlotTest, LookAlikeNamesGetDifferentSlots )
{
    UserAppearancePresetStore store;
    SW_REQUIRE_TRUE( store.savePreset( "Hero", AppearanceSelection{}, AppearanceDatabase{} ) );
    SW_REQUIRE_TRUE( store.savePreset( "hero", AppearanceSelection{}, AppearanceDatabase{} ) );

    const string first = CharacterEditorStoreSubsystem::makeThumbnailSlot( store, "Hero" );
    SW_REQUIRE_TRUE( store.setThumbnailSlot( "Hero", first ) );
    const string second = CharacterEditorStoreSubsystem::makeThumbnailSlot( store, "hero" );
    SW_EXPECT_FALSE( first == second );
    SW_EXPECT_TRUE( ILocalStore::isValidSlotName( first ) );
    SW_EXPECT_TRUE( ILocalStore::isValidSlotName( second ) );
}

/** @brief [CharacterEditorThumbnailSlotTest] 이미 슬롯을 든 프리셋은 같은 슬롯을 다시 받는다(새 썸네일이 앞 것을 덮는다) */
SW_TEST_CASE( CharacterEditorThumbnailSlotTest, PresetKeepsItsSlot )
{
    UserAppearancePresetStore store;
    SW_REQUIRE_TRUE( store.savePreset( "Hero", AppearanceSelection{}, AppearanceDatabase{} ) );
    const string slot = CharacterEditorStoreSubsystem::makeThumbnailSlot( store, "Hero" );
    SW_REQUIRE_TRUE( store.setThumbnailSlot( "Hero", slot ) );
    SW_EXPECT_TRUE( slot == CharacterEditorStoreSubsystem::makeThumbnailSlot( store, "Hero" ) );
}

SW_TEST_FILE_END()

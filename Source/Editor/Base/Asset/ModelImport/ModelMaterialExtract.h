/**
 * @file ModelMaterialExtract.h
 * @brief 모델 머티리얼 꺼내기(Extract Materials)입니다. 모델이 만든 슬롯 머티리얼을 사람이 적는 자리(`<주인>/materials/`)의 손 머티리얼로 베끼고,
 *        원본 `.meta` 의 머티리얼 리맵(`_listMaterialRemap`)에 슬롯 → 새 에셋 GUID 를 적습니다.
 * @details 유니티 ModelImporter 의 Extract Materials(externalObjects)와 같은 자리다. 슬롯 머티리얼은 임포트 산출물(하위 에셋)로 두고 고치려는 사람만 꺼낸다.
 *          슬롯이 손 머티리얼을 가리키게 하는 일은 다시 임포트(`ModelImportMaterial::writeSlotMaterial`)가 한다. 여기는 파일과 서술만 쓰고, 다시 임포트는 부른 쪽이 건다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Path/AbsolutePath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 모델 머티리얼 슬롯 한 줄입니다. */
    struct ModelMaterialSlot
    {
        string _slot;     ///< 슬롯 이름(옆 폴더 `materials/<슬롯>.material` 의 줄기이자 리맵 키)
        string _material; ///< 리맵한 손 머티리얼의 GUID 참조(`guid:…`). 비면 모델이 만든 머티리얼을 쓴다
    };

    /**
     * @struct ModelMaterialExtract
     * @brief 모델 원본 하나의 머티리얼 슬롯 표와 꺼내기입니다. 인스펙터(모델 Import Settings)와 테스트가 함께 쓴다.
     */
    REFLECT( DevReflect )
    struct SW_EDITOR_API ModelMaterialExtract
    {
        REFLECT_BODY( DevReflect );
        /**
         * @brief 모델 원본 @p sourcePath 의 슬롯을 이름 순으로 모읍니다. 마지막 임포트가 쓴 슬롯 머티리얼과, 서술의 리맵에 오른 슬롯(모델에서 사라졌어도)입니다.
         * @details 사람이 둔 머티리얼(곁 `.meta`)은 넣지 않는다.
         * @return 모델 원본 자리가 아니거나 서술 · 슬롯 폴더를 읽지 못하면 오류입니다.
         */
        [[nodiscard]] static expected<vector<ModelMaterialSlot>> collectSlots( const AbsolutePath& sourcePath );
        /**
         * @brief 리맵이 없는 슬롯마다 손 머티리얼을 만들고 서술의 리맵에 적습니다. 이미 리맵이 있는 슬롯은 건너뛴다. 꺼낸 슬롯 수를 돌려준다(0 이면 쓸 것이 없었다).
         * @details 대상 파일이 하나라도 있으면 아무것도 쓰지 않고 `AlreadyExists` 다(손 파일을 덮지 않는다). 만든 파일과 서술 쓰기는 `EditorFileTransaction` 하나로 묶어
         *          도중에 지면 모두 되돌린다. 원본 서술이 없으면 오류다(리맵을 적을 곳이 없다).
         */
        [[nodiscard]] static expected<uint32> extract( const AbsolutePath& sourcePath );

    private:
        /** @brief 슬롯 @p slot 을 꺼낼 손 머티리얼 자리(`<주인>/materials/<모델>_<슬롯>.material`, 소문자)입니다. 모델 원본 자리가 아니면 빈 경로입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static AbsolutePath makeExtractPath( const AbsolutePath& sourcePath, string_view slot );
    };
} // namespace sw::editor

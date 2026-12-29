/**
 * @file AutomationTestImage.h
 * @brief 시나리오 이미지 판정 테스트가 쓰는 단색 그림 도우미입니다.
 */
#pragma once
#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"

namespace sw::test
{
    struct AutomationTestImage
    {
        /** @brief 화소의 세 채널이 모두 @p value 인 그림입니다. */
        static AutomationImage makeFilled( uint32 width, uint32 height, uint8 value )
        {
            AutomationImage image;
            image._width  = width;
            image._height = height;
            image._listRGB.assign( static_cast<size_t>( width ) * height * 3u, value );
            return image;
        }
    };
} // namespace sw::test

#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Window/SplashWindowTestAccess.h"

SW_TEST_FILE_BEGIN( TestSplashImage )

// 스플래시 이미지 스케일러 — 창을 만들지 않으므로 GPU·디스플레이가 필요 없다(`nogpu`).
//
// 스플래시 이미지(`splash.dds`)와 창은 크기가 다르다. Win32 는 `StretchDIBits` 로 창에 맞춰 늘리지만
// X11 의 `XPutImage` 는 1:1 로만 찍어 원본의 좌상단만 보인다. 그래서 늘리기는 우리 코드가 하고,
// 그 계산을 여기서 못 박는다.

namespace
{
    /** @brief BGRA 픽셀 하나를 만듭니다. */
    void writeBgraPixel( sw::vector<uint8>& listPixel, size_t index, uint8 b, uint8 g, uint8 r, uint8 a )
    {
        listPixel[index * 4 + 0] = b;
        listPixel[index * 4 + 1] = g;
        listPixel[index * 4 + 2] = r;
        listPixel[index * 4 + 3] = a;
    }
} // namespace

/**
 * @brief [SplashImageTest] 줄이면 덮는 원본 픽셀들의 평균이 된다
 * @details 최근접으로 뽑으면 2.9배 축소에서 글자와 로고 가장자리가 부서진다. Win32 가
 *          `SetStretchBltMode(HALFTONE)` 로 시키는 것과 같은 일을 우리가 한다.
 */
SW_TEST_CASE( SplashImageTest, DownscaleAveragesTheCoveredPixels )
{
    // 2×2 → 1×1. 네 픽셀의 평균이 나와야 한다.
    sw::vector<uint8> listSource( sw::MathUtil::multiplySize( 2, 2, 4 ), 0 );
    writeBgraPixel( listSource, 0, 0, 0, 0, 255 );
    writeBgraPixel( listSource, 1, 100, 100, 100, 255 );
    writeBgraPixel( listSource, 2, 200, 200, 200, 255 );
    writeBgraPixel( listSource, 3, 0, 0, 0, 255 );

    sw::vector<uint8> listDestination( 1 * 1 * 4, 0xAB );
    sw::SplashWindowTestAccess::scaleBgraImage( listSource.data(), 2, 2, listDestination.data(), 1, 1 );

    // (0 + 100 + 200 + 0) / 4 = 75
    SW_EXPECT_EQUAL( 75, static_cast<int32>( listDestination[0] ) );
    SW_EXPECT_EQUAL( 75, static_cast<int32>( listDestination[1] ) );
    SW_EXPECT_EQUAL( 75, static_cast<int32>( listDestination[2] ) );
    SW_EXPECT_EQUAL( 255, static_cast<int32>( listDestination[3] ) );
}

/**
 * @brief [SplashImageTest] 줄여도 목적지 전체가 채워진다
 * @details 채우는 범위가 원본 크기를 따라가면 목적지의 일부만 그려지고 나머지는 그대로 남는다
 *          (창의 좌상단만 보인다). 한 픽셀이라도 손대지 않은 곳이 있으면 실패한다.
 */
SW_TEST_CASE( SplashImageTest, DownscaleFillsEveryDestinationPixel )
{
    constexpr uint32 kSourceWidth       = 137;
    constexpr uint32 kSourceHeight      = 76;
    constexpr uint32 kDestinationWidth  = 48;
    constexpr uint32 kDestinationHeight = 28;

    // 원본은 전부 불투명한 흰색이다 — 평균도 흰색이므로 "손대지 않은 곳" 과 확실히 구분된다.
    sw::vector<uint8> listSource( static_cast<size_t>( kSourceWidth ) * kSourceHeight * 4, 0xFF );
    sw::vector<uint8> listDestination( static_cast<size_t>( kDestinationWidth ) * kDestinationHeight * 4, 0x00 );

    sw::SplashWindowTestAccess::scaleBgraImage( listSource.data(), kSourceWidth, kSourceHeight,
                                                listDestination.data(), kDestinationWidth, kDestinationHeight );

    size_t untouchedCount = 0;
    for ( size_t byteIndex = 0; byteIndex < listDestination.size(); ++byteIndex )
    {
        if ( listDestination[byteIndex] != 0xFF )
            ++untouchedCount;
    }
    SW_EXPECT_TRUE_MSG( untouchedCount == 0, "목적지에 손대지 않은 픽셀이 남았습니다 — 창의 일부만 그려집니다" );
    SW_EXPECT_EQUAL( size_t( 0 ), untouchedCount );
}

/**
 * @brief [SplashImageTest] 늘리면 원본 픽셀이 그대로 퍼진다
 * @details 늘릴 때는 목적지 한 픽셀이 원본 한 픽셀만 덮으므로 평균이 곧 그 픽셀이다.
 */
SW_TEST_CASE( SplashImageTest, UpscaleReplicatesSourcePixels )
{
    sw::vector<uint8> listSource( 1 * 1 * 4, 0 );
    writeBgraPixel( listSource, 0, 10, 20, 30, 40 );

    sw::vector<uint8> listDestination( 3 * 2 * 4, 0 );
    sw::SplashWindowTestAccess::scaleBgraImage( listSource.data(), 1, 1, listDestination.data(), 3, 2 );

    for ( size_t pixelIndex = 0; pixelIndex < size_t{ 3 } * 2; ++pixelIndex )
    {
        SW_EXPECT_EQUAL( 10, static_cast<int32>( listDestination[pixelIndex * 4 + 0] ) );
        SW_EXPECT_EQUAL( 20, static_cast<int32>( listDestination[pixelIndex * 4 + 1] ) );
        SW_EXPECT_EQUAL( 30, static_cast<int32>( listDestination[pixelIndex * 4 + 2] ) );
        SW_EXPECT_EQUAL( 40, static_cast<int32>( listDestination[pixelIndex * 4 + 3] ) );
    }
}

/**
 * @brief [SplashImageTest] 빈 입력에는 아무것도 하지 않는다
 * @details 스플래시는 이미지 로드가 실패해도 떠야 한다 — 그때 이 함수가 0 으로 나누거나 버퍼 밖을
 *          쓰면 로고가 없는 것이 아니라 시작 자체가 죽는다.
 */
SW_TEST_CASE( SplashImageTest, EmptyInputIsLeftAlone )
{
    sw::vector<uint8>       listDestination( 2 * 2 * 4, 0x7F );
    const sw::vector<uint8> listExpected = listDestination;

    sw::SplashWindowTestAccess::scaleBgraImage( nullptr, 4, 4, listDestination.data(), 2, 2 );
    sw::vector<uint8> listSource( 4 * 4 * 4, 0xFF );
    sw::SplashWindowTestAccess::scaleBgraImage( listSource.data(), 0, 4, listDestination.data(), 2, 2 );
    sw::SplashWindowTestAccess::scaleBgraImage( listSource.data(), 4, 4, listDestination.data(), 0, 2 );

    SW_EXPECT_TRUE_MSG( listDestination == listExpected, "빈 입력인데 목적지를 건드렸습니다" );
}

SW_TEST_FILE_END()

// 실제 에셋으로 재 보는 케이스는 두지 않는다 — 이 버그를 구분하지 못한다. 좌상단만 그리는 변이에도
// (1) 전체 평균색, (2) 네 분면 평균색 비교가 둘 다 통과한다(지금 아트의 좌상단이 그림 전체와 색 분포가
// 비슷하다). 잡지 못하는 검사는 "실제 그림도 본다" 는 거짓 안심만 만든다 — 위의 합성 케이스들은 같은 변이에서
// 진다(`DownscaleAveragesTheCoveredPixels` · `UpscaleReplicatesSourcePixels`).
// 진짜 그림을 보려면 창을 띄워 픽셀을 되읽어야 하고, 그것은 `hostgpu` 쪽 일이다.

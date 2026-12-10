// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

#include <memory>

#include <gtest/gtest.h>

#include <QtCore/QThread>

#include <nx/media/ffmpeg/frame_info.h>
#include <nx/utils/elapsed_timer.h>
#include <transcoding/filters/dewarping_image_filter.h>
#include <utils/common/aspect_ratio.h>

std::ostream& operator<<(std::ostream& s, const QPoint& point)
{
    return s << "{x: " << point.x() << ", y: " << point.y() << "}";
}

std::ostream& operator<<(std::ostream& s, const QPointF& point)
{
    return s << "{x: " << point.x() << ", y: " << point.y() << "}";
}

std::ostream& operator<<(std::ostream& s, const QSize& size)
{
    return s << "{width: " << size.width() << ", height: " << size.height() << "}";
}

namespace transcoding::filters::test {

using namespace nx::vms::api::dewarping;

struct When
{
    const CameraProjection cameraProjection;
    const FisheyeCameraMount mount = FisheyeCameraMount::wall;
    const int panoFactor = 1;
    const QPoint sourceCoords;
    const qreal cameraRollDegrees = 0;
    const QPointF horizonCorrectionDegrees{0, 0};
    const QPointF viewAngleDegrees{0, 0};
    const qreal fovDegrees = 30;
    const QSize frameSize;

    When( //< Fisheye constructor.
        const CameraProjection cameraProjection,
        const FisheyeCameraMount mount,
        const int panoFactor,
        const QPoint& sourceCoords,
        const qreal cameraRollDegrees = 0,
        const QPointF& viewAngleDegrees = QPointF(),
        const qreal fovDegrees = 30,
        const QSize& frameSize = QSize(1920, 1080))
        :
        cameraProjection(cameraProjection),
        mount(mount),
        panoFactor(panoFactor),
        sourceCoords(sourceCoords),
        cameraRollDegrees(cameraRollDegrees),
        viewAngleDegrees(viewAngleDegrees),
        fovDegrees(fovDegrees),
        frameSize(frameSize)
    {
    }

    When( //< 360VR constructor.
        const int panoFactor,
        const QPoint& sourceCoords,
        const QPointF& horizonCorrectionDegrees = QPointF(),
        const QPointF& viewAngleDegrees = QPointF(),
        const qreal fovDegrees = 30,
        const QSize& frameSize = QSize(2048, 1024))
        :
        cameraProjection(CameraProjection::equirectangular360),
        panoFactor(panoFactor),
        sourceCoords(sourceCoords),
        horizonCorrectionDegrees(horizonCorrectionDegrees),
        viewAngleDegrees(viewAngleDegrees),
        fovDegrees(fovDegrees),
        frameSize(frameSize)
    {
    }
};

struct Expect
{
    const QPoint targetCoords;
    const QSize targetFrameSize{1920, 1080};

    Expect(const QPoint& targetCoords, const QSize& targetFrameSize = QSize(1920, 1080)):
        targetCoords(targetCoords),
        targetFrameSize(targetFrameSize)
    {
    }
};

struct TestParams
{
    When when;
    Expect expect;
};

void PrintTo(const TestParams& params, ::std::ostream* s)
{
    *s << "\n\t";
    if (MediaData::isFisheye(params.when.cameraProjection))
    {
        *s << "Fisheye lens projection: " << params.when.cameraProjection << "\n\t";
        *s << "Mount: " << params.when.mount << "\n\t";
        *s << "Pano factor: " << params.when.panoFactor << "\n\t";
        *s << "Camera roll (degrees): " << params.when.cameraRollDegrees << "\n\t";
    }
    else
    {
        *s << "360VR camera projection: " << params.when.cameraProjection << "\n\t";
        *s << "Pano factor: " << params.when.panoFactor << "\n\t";
        *s << "Horizon correction (degrees): " << params.when.horizonCorrectionDegrees << "\n\t";
    }

    *s << "View rotation (degrees): " << params.when.viewAngleDegrees << "\n\t";
    *s << "FOV (degrees): " << params.when.fovDegrees << "\n\t";
    *s << "Frame size: " << params.when.frameSize << "\n\t";
    *s << "Source coords: " << params.when.sourceCoords << "\n";
}

class DewarpingImageFilterTest:
    public testing::TestWithParam<TestParams>,
    public QnDewarpingImageFilter
{
protected:
    void setParameters(const When& when)
    {
        MediaData mediaData;
        mediaData.enabled = true;
        mediaData.cameraProjection = when.cameraProjection;

        if (MediaData::isFisheye(when.cameraProjection))
        {
            mediaData.viewMode = when.mount;
            mediaData.fovRot = when.cameraRollDegrees;

            // For 1920x1080 frame these parameters give 1800x1000 fisheye ellipse with center
            // at {1000; 1000} - i.e. an ellipse inscribed into {100; 0} - {1900; 1000} rectangle.
            mediaData.xCenter = 0.5208;
            mediaData.yCenter = 0.4630;
            mediaData.radius = 0.4688;
            mediaData.hStretch = 1.8;
        }
        else
        {
            mediaData.sphereAlpha = when.horizonCorrectionDegrees.x();
            mediaData.sphereBeta = when.horizonCorrectionDegrees.y();
        }

        ViewData viewData;
        viewData.enabled = true;
        viewData.xAngle = qDegreesToRadians(when.viewAngleDegrees.x());
        viewData.yAngle = qDegreesToRadians(when.viewAngleDegrees.y());
        viewData.fov = qDegreesToRadians(when.fovDegrees);
        viewData.panoFactor = when.panoFactor;

        QnDewarpingImageFilter::setParameters(mediaData, viewData);
        m_viewSize = updatedResolution(when.frameSize);
        updateDewarpingParameters(
            QnAspectRatio(when.frameSize).toFloat(), QnAspectRatio(m_viewSize).toFloat());
    }

    QPoint transformed(const QPoint& viewCoord) const
    {
        return QnDewarpingImageFilter::transformed(viewCoord.x(), viewCoord.y(), m_viewSize)
            .toPoint();
    }

protected:
    QSize m_viewSize;
};

TEST_P(DewarpingImageFilterTest, Transformations)
{
    TestParams params = GetParam();
    setParameters(params.when);
    ASSERT_EQ(m_viewSize, params.expect.targetFrameSize);
    ASSERT_EQ(transformed(params.when.sourceCoords), params.expect.targetCoords);
}

static const std::vector<TestParams> kDewarpingImageFilterTestParams({
    // Rectilinear view, Equidistant fisheye lens, Wall mount.
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1000, 579))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(976, 626))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(974, 848))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(967, 896))},

    // Rectilinear view, Stereographic fisheye lens, Wall mount.
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1000, 579))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(981, 616))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(978, 804))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(971, 851))},

    // Rectilinear view, Equisolid fisheye lens, Wall mount.
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1000, 579))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(974, 631))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(972, 869))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(965, 917))},

    // Equirectangular view (180 degrees), Equidistant fisheye lens, Wall mount.
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1058, 546),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1030, 587),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1058, 471),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1029, 795),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1029, 838),
            /*targetFrameSize*/ QSize(2032, 1018))},

    // Equirectangular view (180 degrees), Stereographic fisheye lens, Wall mount.
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1058, 546),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1036, 578),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1058, 471),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1034, 754),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1034, 795),
            /*targetFrameSize*/ QSize(2032, 1018))},

    // Equirectangular view (180 degrees), Equisolid fisheye lens, Wall mount.
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1058, 546),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1027, 592),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1058, 471),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1026, 815),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1027, 857),
            /*targetFrameSize*/ QSize(2032, 1018))},

    // Equirectangular view (360 degrees), Equidistant fisheye lens, Wall mount.
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1500, 386),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1440, 410),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1461, 565),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1430, 589),
            /*targetFrameSize*/ QSize(2880, 720))},

    // Equirectangular view (360 degrees), Stereographic fisheye lens, Wall mount.
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1500, 386),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1453, 405),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1467, 535),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1440, 559),
            /*targetFrameSize*/ QSize(2880, 720))},

    // Equirectangular view (360 degrees), Equisolid fisheye lens, Wall mount.
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1500, 386),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45),
        Expect(
            /*targetCoords*/ QPoint(1434, 413),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1458, 579),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::wall,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1425, 603),
            /*targetFrameSize*/ QSize(2880, 720))},

    // Rectilinear view, Equidistant fisheye lens, Table mount.
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1000, 496))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(922, 472))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1290, 536))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1308, 487))},

    // Rectilinear view, Stereographic fisheye lens, Table mount.
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1000, 513))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(938, 494))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1233, 544))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1250, 504))},

    // Rectilinear view, Equisolid fisheye lens, Table mount.
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1000, 487))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(914, 461))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1318, 532))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1337, 478))},

    // Equirectangular view (180 degrees), Equidistant fisheye lens, Table mount.
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1058, 153),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(949, 137),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(609, 323),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(523, 342),
            /*targetFrameSize*/ QSize(2032, 1018))},

    // Equirectangular view (180 degrees), Stereographic fisheye lens, Table mount.
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1058, 184),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(956, 162),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(669, 353),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(588, 367),
            /*targetFrameSize*/ QSize(2032, 1018))},

    // Equirectangular view (180 degrees), Equisolid fisheye lens, Table mount.
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1058, 140),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(947, 126),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(582, 310),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(494, 331),
            /*targetFrameSize*/ QSize(2032, 1018))},

    // Equirectangular view (360 degrees), Equidistant fisheye lens, Table mount.
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1500, 108),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1349, 103),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(863, 228),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(763, 246),
            /*targetFrameSize*/ QSize(2880, 720))},

    // Equirectangular view (360 degrees), Stereographic fisheye lens, Table mount.
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1500, 130),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1360, 123),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(949, 250),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(858, 264),
            /*targetFrameSize*/ QSize(2880, 720))},

    // Equirectangular view (360 degrees), Equisolid fisheye lens, Table mount.
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1500, 99),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1345, 95),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(825, 219),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::table,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(721, 238),
            /*targetFrameSize*/ QSize(2880, 720))},

    // Rectilinear view, Equidistant fisheye lens, Ceiling mount.
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1000, 496))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(923, 520))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1290, 536))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1226, 500))},

    // Rectilinear view, Stereographic fisheye lens, Ceiling mount.
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1000, 513))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(940, 532))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1233, 544))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1181, 516))},

    // Rectilinear view, Equisolid fisheye lens, Ceiling mount.
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1000, 487))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(915, 514))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1318, 532))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(1249, 492))},

    // Equirectangular view (180 degrees), Equidistant fisheye lens, Ceiling mount.
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1058, 153),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(949, 137),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(609, 323),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(523, 342),
            /*targetFrameSize*/ QSize(2032, 1018))},

    // Equirectangular view (180 degrees), Stereographic fisheye lens, Ceiling mount.
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1058, 184),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(956, 162),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(669, 353),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(588, 367),
            /*targetFrameSize*/ QSize(2032, 1018))},

    // Equirectangular view (180 degrees), Equisolid fisheye lens, Ceiling mount.
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1058, 140),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(947, 126),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1016, 509),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(582, 310),
            /*targetFrameSize*/ QSize(2032, 1018))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(508, 764),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(494, 331),
            /*targetFrameSize*/ QSize(2032, 1018))},

    // Equirectangular view (360 degrees), Equidistant fisheye lens, Ceiling mount.
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1500, 108),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1349, 103),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(863, 228),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equidistant,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(763, 246),
            /*targetFrameSize*/ QSize(2880, 720))},

    // Equirectangular view (360 degrees), Stereographic fisheye lens, Ceiling mount.
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1500, 130),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1360, 123),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(949, 250),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::stereographic,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(858, 264),
            /*targetFrameSize*/ QSize(2880, 720))},

    // Equirectangular view (360 degrees), Equisolid fisheye lens, Ceiling mount.
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1500, 99),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 0,
            /*viewAngleDegrees*/ QPointF(0, 15)),
        Expect(
            /*targetCoords*/ QPoint(1345, 95),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1440, 360),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(825, 219),
            /*targetFrameSize*/ QSize(2880, 720))},
    TestParams{
        When(
            CameraProjection::equisolid,
            FisheyeCameraMount::ceiling,
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(720, 540),
            /*cameraRollDegrees*/ 45,
            /*viewAngleDegrees*/ QPointF(120, 30)),
        Expect(
            /*targetCoords*/ QPoint(721, 238),
            /*targetFrameSize*/ QSize(2880, 720))},

    // Rectilinear view, 360VR panoramic camera.
    TestParams{
        When(
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540)),
        Expect(
            /*targetCoords*/ QPoint(740, 692),
            /*targetFrameSize*/ QSize(1440, 1448))},
    TestParams{
        When(
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810)),
        Expect(
            /*targetCoords*/ QPoint(700, 738),
            /*targetFrameSize*/ QSize(1440, 1448))},
    TestParams{
        When(
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(960, 540),
            /*horizonCorrectionDegrees*/ QPointF(80, -50),
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(707, 1000),
            /*targetFrameSize*/ QSize(1440, 1448))},
    TestParams{
        When(
            /*panoFactor*/ 1,
            /*sourceCoords*/ QPoint(480, 810),
            /*horizonCorrectionDegrees*/ QPointF(80, -50),
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(707, 1094),
            /*targetFrameSize*/ QSize(1440, 1448))},

    // Equirectangular view (180 degrees), 360VR panoramic camera.
    TestParams{
        When(
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1024, 512)),
        Expect(
            /*targetCoords*/ QPoint(1024, 511),
            /*targetFrameSize*/ QSize(2048, 1024))},
    TestParams{
        When(
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(480, 810)),
        Expect(
            /*targetCoords*/ QPoint(979, 536),
            /*targetFrameSize*/ QSize(2048, 1024))},
    TestParams{
        When(
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(1024, 512),
            /*horizonCorrectionDegrees*/ QPointF(80, -50),
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1012, 743),
            /*targetFrameSize*/ QSize(2048, 1024))},
    TestParams{
        When(
            /*panoFactor*/ 2,
            /*sourceCoords*/ QPoint(480, 810),
            /*horizonCorrectionDegrees*/ QPointF(80, -50),
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1020, 788),
            /*targetFrameSize*/ QSize(2048, 1024))},

    // Equirectangular view (360 degrees), 360VR panoramic camera.
    TestParams{
        When(
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1448, 362)),
        Expect(
            /*targetCoords*/ QPoint(1448, 361),
            /*targetFrameSize*/ QSize(2896, 724))},
    TestParams{
        When(
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(480, 810)),
        Expect(
            /*targetCoords*/ QPoint(1367, 380),
            /*targetFrameSize*/ QSize(2896, 724))},
    TestParams{
        When(
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(1448, 362),
            /*horizonCorrectionDegrees*/ QPointF(80, -50),
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1431, 525),
            /*targetFrameSize*/ QSize(2896, 724))},
    TestParams{
        When(
            /*panoFactor*/ 4,
            /*sourceCoords*/ QPoint(480, 810),
            /*horizonCorrectionDegrees*/ QPointF(80, -50),
            /*viewAngleDegrees*/ QPointF(-40, 30)),
        Expect(
            /*targetCoords*/ QPoint(1437, 564),
            /*targetFrameSize*/ QSize(2896, 724))},
});

INSTANTIATE_TEST_SUITE_P(
    DewarpingImageFilterTest,
    DewarpingImageFilterTest,
    ::testing::ValuesIn(kDewarpingImageFilterTestParams));

TEST(DewarpingImageFilterTest, bilinearFiltering)
{
    static const int kStride = 64;
    static const int kHeight = 4;
    uint8_t buffer[kStride * kHeight];

    static const int kX = 2;
    static const int kY = 1;
    int kOffset = kX + kStride * kY;

    buffer[kOffset] = 0;
    buffer[kOffset + 1] = 255;
    buffer[kOffset + kStride] = 255;
    buffer[kOffset + kStride + 1] = 255;

    uint8_t pixel = QnDewarpingImageFilter::getPixel(buffer, kStride, kX, kY, kStride, kHeight);
    ASSERT_EQ(0, pixel);

    pixel = QnDewarpingImageFilter::getPixel(buffer, kStride, kX + 1, kY + 1, kStride, kHeight);
    ASSERT_EQ(256 - 1, pixel);

    pixel = QnDewarpingImageFilter::getPixel(buffer, kStride, kX + 0.5, kY, kStride, kHeight);
    ASSERT_EQ(128 - 1, pixel);

    pixel = QnDewarpingImageFilter::getPixel(buffer, kStride, kX, kY + 0.5, kStride, kHeight);
    ASSERT_EQ(128 - 1, pixel);

    pixel =
        QnDewarpingImageFilter::getPixel(buffer, kStride, kX + 0.5, kY + 0.5, kStride, kHeight);
    ASSERT_EQ(128 + 64 - 1, pixel);

    pixel =
        QnDewarpingImageFilter::getPixel(buffer, kStride, kX + 0.5, kY + 0.75, kStride, kHeight);
    ASSERT_EQ(128 + 64 + 32 - 1, pixel);
}

// Times the per-frame cost of the filter on a 1280x1280 fisheye frame: the one-off map build,
// then the steady remap of each frame. Run explicitly:
// --gtest_also_run_disabled_tests --gtest_filter=*DewarpPerFrame*
TEST(DewarpingImageFilterTest, DISABLED_DewarpPerFrame)
{
    static constexpr int kSize = 1280;
    static constexpr int kFrames = 100;

    MediaData mediaData;
    mediaData.enabled = true;
    mediaData.cameraProjection = CameraProjection::equidistant;
    mediaData.viewMode = FisheyeCameraMount::ceiling;

    ViewData viewData;
    viewData.enabled = true;
    viewData.yAngle = qDegreesToRadians(40.0);
    viewData.fov = qDegreesToRadians(70.0);

    CLVideoDecoderOutputPtr frame(new CLVideoDecoderOutput(kSize, kSize, AV_PIX_FMT_YUV420P));
    for (int plane = 0; plane < 3 && frame->data[plane]; ++plane)
    {
        const int h = plane == 0 ? kSize : kSize / 2;
        memset(frame->data[plane], 128, frame->linesize[plane] * h);
    }

    QnDewarpingImageFilter filter(mediaData, viewData);
    nx::utils::ElapsedTimer timer(nx::utils::ElapsedTimerState::started);
    ASSERT_FALSE(filter.updateImage(frame).isNull());
    const auto firstFrameMs = timer.elapsed().count();

    timer.restart();
    for (int i = 0; i < kFrames; ++i)
        ASSERT_FALSE(filter.updateImage(frame).isNull());
    const auto steadyMs = timer.elapsed().count();

    std::cout << "Map build + first frame: " << firstFrameMs << " ms\n"
        << "Steady state: " << (double) steadyMs / kFrames << " ms/frame ("
        << kFrames * 1000.0 / steadyMs << " fps) over " << kFrames << " frames, "
        << QThread::idealThreadCount() << " cores\n";
}

} // namespace transcoding::filters::test

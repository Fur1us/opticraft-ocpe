#include "Frustrum.h"

#include "AxisAlignedBB.h"
#include "ClippingHelper.h"
#include "ClippingHelperImpl.h"
#include "platform/PlatformConfig.h"

Frustrum::Frustrum()
{
	clippingHelper = ClippingHelperImpl::getInstance();
	xPosition = 0.0;
	yPosition = 0.0;
	zPosition = 0.0;
	xPositionF = 0.0f;
	yPositionF = 0.0f;
	zPositionF = 0.0f;
}

void Frustrum::setPosition(double d, double d1, double d2)
{
	xPosition = d;
	yPosition = d1;
	zPosition = d2;
	xPositionF = static_cast<float>(d);
	yPositionF = static_cast<float>(d1);
	zPositionF = static_cast<float>(d2);
}

bool Frustrum::isBoxInFrustum(double d, double d1, double d2, double d3, double d4, double d5)
{
#if PLATFORM_CONSOLE_LOW
	return clippingHelper->isBoxInFrustumF(
		static_cast<float>(d) - xPositionF, static_cast<float>(d1) - yPositionF, static_cast<float>(d2) - zPositionF,
		static_cast<float>(d3) - xPositionF, static_cast<float>(d4) - yPositionF, static_cast<float>(d5) - zPositionF);
#else
	return clippingHelper->isBoxInFrustum(d - xPosition, d1 - yPosition, d2 - zPosition, d3 - xPosition, d4 - yPosition, d5 - zPosition);
#endif
}

bool Frustrum::isBoundingBoxInFrustum(AxisAlignedBB *axisalignedbb)
{
#if PLATFORM_CONSOLE_LOW
	return clippingHelper->isBoxInFrustumF(
		static_cast<float>(axisalignedbb->minX) - xPositionF, static_cast<float>(axisalignedbb->minY) - yPositionF, static_cast<float>(axisalignedbb->minZ) - zPositionF,
		static_cast<float>(axisalignedbb->maxX) - xPositionF, static_cast<float>(axisalignedbb->maxY) - yPositionF, static_cast<float>(axisalignedbb->maxZ) - zPositionF);
#else
	return isBoxInFrustum(axisalignedbb->minX, axisalignedbb->minY, axisalignedbb->minZ, axisalignedbb->maxX, axisalignedbb->maxY, axisalignedbb->maxZ);
#endif
}

int Frustrum::classifyBoundingBox(AxisAlignedBB *axisalignedbb)
{
#if PLATFORM_CONSOLE_LOW
	return clippingHelper->classifyBoxF(
		static_cast<float>(axisalignedbb->minX) - xPositionF, static_cast<float>(axisalignedbb->minY) - yPositionF, static_cast<float>(axisalignedbb->minZ) - zPositionF,
		static_cast<float>(axisalignedbb->maxX) - xPositionF, static_cast<float>(axisalignedbb->maxY) - yPositionF, static_cast<float>(axisalignedbb->maxZ) - zPositionF);
#else
	// The planes are camera-relative, so the box has to be too -- same shift
	// isBoxInFrustum applies.
	return clippingHelper->classifyBox(
		axisalignedbb->minX - xPosition, axisalignedbb->minY - yPosition, axisalignedbb->minZ - zPosition,
		axisalignedbb->maxX - xPosition, axisalignedbb->maxY - yPosition, axisalignedbb->maxZ - zPosition);
#endif
}

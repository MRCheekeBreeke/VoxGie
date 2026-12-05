#pragma once
#include <cmath>
namespace voxgie {
// Conservative 16^3 chunk sphere against camera-space frustum planes. The
// sphere (radius 14 > 8*sqrt(3)) contains the cube in every camera rotation.
class ChunkFrustum {
    double maxdist_,x_slope_,x_margin_,y_margin_;
    static constexpr double radius=14.0, y_slope=0.65;
public:
    ChunkFrustum(double maxdist,double aspect):maxdist_(maxdist),x_slope_(aspect*y_slope),
        x_margin_(radius*std::sqrt(1+x_slope_*x_slope_)),y_margin_(radius*std::sqrt(1+y_slope*y_slope)) {}
    bool visible(double x,double y,double z) const noexcept {
        return z>=-radius && z<=maxdist_+radius &&
            std::abs(x)<=z*x_slope_+x_margin_ && std::abs(y)<=z*y_slope+y_margin_;
    }
    bool visible_scaled(double x,double y,double z,double scale) const noexcept {
        const double r=radius*scale;
        return z>=-r && z<=maxdist_+r &&
            std::abs(x)<=z*x_slope_+x_margin_*scale && std::abs(y)<=z*y_slope+y_margin_*scale;
    }
};
}

#include <pybind11/pybind11.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace py = pybind11;

namespace {

// Pillow draws RGBA; the frame transport expects premultiplied BGRA (B,G,R,A byte order).
py::bytes premultiply_bgra(py::bytes rgba_bytes, uint32_t width, uint32_t height) {
  const std::string rgba = rgba_bytes;
  const size_t expected = static_cast<size_t>(width) * height * 4u;
  if (width == 0 || height == 0 || rgba.size() != expected) {
    throw std::invalid_argument("premultiply_bgra: rgba must be exactly width*height*4 bytes");
  }
  std::vector<uint8_t> out(expected);
  const auto* src = reinterpret_cast<const uint8_t*>(rgba.data());
  for (size_t i = 0; i < expected; i += 4) {
    const uint32_t r = src[i + 0];
    const uint32_t g = src[i + 1];
    const uint32_t b = src[i + 2];
    const uint32_t a = src[i + 3];
    out[i + 0] = static_cast<uint8_t>((b * a + 127u) / 255u);
    out[i + 1] = static_cast<uint8_t>((g * a + 127u) / 255u);
    out[i + 2] = static_cast<uint8_t>((r * a + 127u) / 255u);
    out[i + 3] = static_cast<uint8_t>(a);
  }
  return py::bytes(reinterpret_cast<const char*>(out.data()), out.size());
}

}  // namespace

PYBIND11_MODULE(_native, m) {
  m.doc() = "CardKit Python SDK native helpers (pybind11 bridge for the Pillow Canvas backend).";
  m.attr("__version__") = "0.1.0";
  m.def("premultiply_bgra", &premultiply_bgra, py::arg("rgba"), py::arg("width"), py::arg("height"),
        "Convert Pillow RGBA bytes to premultiplied BGRA frame bytes (width*height*4).");
}

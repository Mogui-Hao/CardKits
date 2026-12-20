// SPDX-License-Identifier: MIT
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include "provider_channel.h"
#include "frame_transport.h"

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

std::wstring Wide(std::string const& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

py::dict envelope_to_dict(const cardkit::v1::Envelope& env) {
  using E = cardkit::v1::Envelope;
  py::dict d;
  d["seq"] = env.seq();
  d["protocol_version"] = env.protocol_version();
  switch (env.body_case()) {
    case E::kWelcome: {
      d["type"] = "welcome";
      const auto& w = env.welcome();
      d["selected"] = w.selected(); d["session_id"] = w.session_id(); d["host_version"] = w.host_version(); d["dpi"] = w.dpi();
      break;
    }
    case E::kCreateInstance: {
      d["type"] = "create_instance";
      const auto& c = env.create_instance();
      d["instance_id"] = c.instance_id(); d["card_type"] = c.card_type();
      d["size_w"] = c.size_class().w(); d["size_h"] = c.size_class().h(); d["init_kv_json"] = c.init_kv_json();
      break;
    }
    case E::kDestroyInstance: d["type"] = "destroy_instance"; d["instance_id"] = env.destroy_instance().instance_id(); break;
    case E::kRequestUpdate: d["type"] = "request_update"; d["instance_id"] = env.request_update().instance_id(); d["reason"] = static_cast<int>(env.request_update().reason()); break;
    case E::kResize: d["type"] = "resize"; d["instance_id"] = env.resize().instance_id(); d["size_w"] = env.resize().size_class().w(); d["size_h"] = env.resize().size_class().h(); d["pixel_w"] = env.resize().pixel_size().w(); d["pixel_h"] = env.resize().pixel_size().h(); d["dpi"] = env.resize().dpi(); break;
    case E::kVisible: d["type"] = "visible"; d["instance_id"] = env.visible().instance_id(); d["visible"] = env.visible().visible(); break;
    case E::kEvent: d["type"] = "event"; d["instance_id"] = env.event().instance_id(); d["event_type"] = static_cast<int>(env.event().type()); d["hit_id"] = env.event().hit_id(); d["local_x"] = env.event().local_x(); d["local_y"] = env.event().local_y(); d["modifiers"] = env.event().modifiers(); break;
    case E::kStateChanged: d["type"] = "state_changed"; d["instance_id"] = env.state_changed().instance_id(); d["kv_json"] = env.state_changed().kv_json(); break;
    case E::kSurfaceAllocated: {
      d["type"] = "surface_allocated";
      const auto& s = env.surface_allocated();
      d["instance_id"] = s.instance_id(); d["generation"] = s.generation(); d["handle"] = s.handle(); d["slot_count"] = s.slot_count(); d["slot_stride"] = s.slot_stride(); d["header_size"] = s.header_size(); d["width"] = s.width(); d["height"] = s.height();
      break;
    }
    case E::kSurfaceReleased: d["type"] = "surface_released"; d["instance_id"] = env.surface_released().instance_id(); d["generation"] = env.surface_released().generation(); break;
    case E::kFrameAck: d["type"] = "frame_ack"; d["instance_id"] = env.frame_ack().instance_id(); d["frame_seq"] = env.frame_ack().seq(); break;
    case E::kAck: d["type"] = "ack"; d["ack_seq"] = env.ack().seq(); d["code"] = env.ack().code(); d["message"] = env.ack().message(); break;
    case E::kActionRequest: d["type"] = "action_request"; d["instance_id"] = env.action_request().instance_id(); break;
    default: d["type"] = "other"; d["body_case"] = static_cast<int>(env.body_case()); break;
  }
  return d;
}

class PyChannel {
 public:
  bool connect(const std::string& pipe, const std::string& token, const std::vector<std::string>& card_types) {
    if (!channel_.Connect(Wide(pipe), 4000)) return false;
    return channel_.Handshake(Wide(token), card_types);
  }
  py::object read(int timeout_ms) {
    cardkit::v1::Envelope env;
    const int result = channel_.Read(env, timeout_ms);
    if (result == 1) return envelope_to_dict(env);
    if (result == -1) return py::none();
    throw std::runtime_error(result == 0 ? "Provider pipe closed" : "malformed control frame");
  }
  bool send_ack(uint64_t ack_seq, int code, const std::string& message) {
    cardkit::v1::Envelope env; env.set_seq(next_seq_++); env.set_protocol_version(1);
    auto* a = env.mutable_ack(); a->set_seq(ack_seq); a->set_code(code); a->set_message(message);
    return channel_.Send(env);
  }
  bool send_heartbeat(uint64_t hb_seq) {
    cardkit::v1::Envelope env; env.set_seq(next_seq_++); env.set_protocol_version(1);
    auto* h = env.mutable_heartbeat(); h->set_seq(hb_seq); h->set_sent_time_unix_ms(static_cast<uint64_t>(GetTickCount64()));
    return channel_.Send(env);
  }
  bool send_frame_update(uint64_t instance_id, uint64_t seq, uint32_t slot_index, uint64_t generation, py::object hits) {
    cardkit::v1::Envelope env; env.set_seq(next_seq_++); env.set_protocol_version(1);
    auto* f = env.mutable_frame_update(); f->set_instance_id(instance_id); f->set_seq(seq); f->set_slot_index(slot_index); f->set_generation(generation);
    if (!hits.is_none()) {
      for (py::handle item : hits) {
        py::dict d = py::reinterpret_borrow<py::dict>(item);
        auto* h = f->add_hits();
        h->set_id(d["id"].cast<uint32_t>());
        auto* r = h->mutable_rect();
        r->set_x(d["x"].cast<int32_t>()); r->set_y(d["y"].cast<int32_t>());
        r->set_w(d["w"].cast<int32_t>()); r->set_h(d["h"].cast<int32_t>());
        h->set_kind(static_cast<cardkit::v1::HitKind>(d["kind"].cast<int>()));
        if (d.contains("pass_through")) h->set_pass_through(d["pass_through"].cast<bool>());
        if (d.contains("cursor")) h->set_cursor(static_cast<cardkit::v1::Cursor>(d["cursor"].cast<int>()));
      }
    }
    return channel_.Send(env);
  }
  void close() { channel_.Close(); }
 private:
  cardkit::sdk::ProviderChannel channel_;
  uint64_t next_seq_ = 1000;
};

class PyFrameTransport {
 public:
  PyFrameTransport() = default;
  bool open(uint64_t handle_value) {
    std::wstring error;
    return transport_.Open(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(handle_value)), &error);
  }
  int commit(uint64_t seq, py::bytes pixels) {
    const std::string data = pixels;
    const size_t expected = static_cast<size_t>(transport_.width()) * transport_.height() * 4u;
    if (data.size() != expected) return 2;
    const auto status = transport_.Commit(seq, reinterpret_cast<const uint8_t*>(data.data()), transport_.width() * 4u);
    if (status == cardkit::frame::CommitStatus::kPublished) return 0;
    if (status == cardkit::frame::CommitStatus::kPending) return 1;
    return 2;
  }
  bool flush_pending() { return transport_.FlushPending(); }
  bool has_pending() const { return transport_.has_pending(); }
  int slot_state(uint32_t index) const { return static_cast<int>(transport_.SlotStateAt(index)); }
  uint32_t width() const { return transport_.width(); }
  uint32_t height() const { return transport_.height(); }
  uint64_t last_published_seq() const { return transport_.last_published_seq(); }
  uint32_t last_published_slot() const { return transport_.last_published_slot(); }
  void close() { transport_.Close(); }
 private:
  cardkit::frame::ProviderFrameTransport transport_;
};

}  // namespace

PYBIND11_MODULE(_native, m) {
  m.doc() = "CardKit Python SDK native helpers (pybind11 bridge for the Pillow Canvas backend).";
  m.attr("__version__") = "0.1.0";
  m.def("premultiply_bgra", &premultiply_bgra, py::arg("rgba"), py::arg("width"), py::arg("height"),
        "Convert Pillow RGBA bytes to premultiplied BGRA frame bytes (width*height*4).");
  py::class_<PyChannel>(m, "ProviderChannel")
      .def(py::init<>())
      .def("connect", &PyChannel::connect)
      .def("read", &PyChannel::read)
      .def("send_ack", &PyChannel::send_ack, py::arg("ack_seq"), py::arg("code") = 0, py::arg("message") = "")
      .def("send_heartbeat", &PyChannel::send_heartbeat)
      .def("send_frame_update", &PyChannel::send_frame_update, py::arg("instance_id"), py::arg("seq"), py::arg("slot_index"), py::arg("generation"), py::arg("hits") = py::none())
      .def("close", &PyChannel::close);
  py::class_<PyFrameTransport>(m, "ProviderFrameTransport")
      .def(py::init<>())
      .def("open", &PyFrameTransport::open)
      .def("commit", &PyFrameTransport::commit)
      .def("flush_pending", &PyFrameTransport::flush_pending)
      .def("has_pending", &PyFrameTransport::has_pending)
      .def("slot_state", &PyFrameTransport::slot_state)
      .def("width", &PyFrameTransport::width)
      .def("height", &PyFrameTransport::height)
      .def("last_published_seq", &PyFrameTransport::last_published_seq)
      .def("last_published_slot", &PyFrameTransport::last_published_slot)
      .def("close", &PyFrameTransport::close);
}

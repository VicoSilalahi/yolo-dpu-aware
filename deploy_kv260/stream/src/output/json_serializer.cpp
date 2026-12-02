#include "json_serializer.hpp"

#include <cstddef>
#include <iomanip>
#include <sstream>
#include <string>

namespace kv260::stream {

// Manual serialisation keeps the dependency surface small and the output shape
// stable. All floating-point values (coordinates, confidence, timings) use a
// fixed four-decimal representation so line-oriented consumers see a consistent
// schema. The result is one line by construction (no embedded newlines).
std::string to_json(const FrameResult& res) {
  std::ostringstream out;
  out << std::fixed << std::setprecision(4);
  // Frame-level envelope: identity, source/hardware timestamp, run-wide unique
  // count, and the three inference stage timings.
  out << "{\"frame_id\":" << res.frame_id
      << ",\"timestamp_ms\":" << res.timestamp_ms
      << ",\"unique_total\":" << res.unique_total
      << ",\"timing\":{\"preprocess_ms\":" << res.timing.preprocess_ms
      << ",\"dpu_ms\":" << res.timing.dpu_ms
      << ",\"postprocess_ms\":" << res.timing.postprocess_ms << "}"
      << ",\"detections\":[";
  // Per-detection object. class_id is the model index and class_name is the
  // matching kClassNames entry. Mask bytes are deliberately absent.
  for (std::size_t i = 0; i < res.detections.size(); ++i) {
    const auto& d = res.detections[i];
    if (i > 0) out << ",";
    out << "{\"class_id\":" << d.class_id
        << ",\"class_name\":\"" << kClassNames[d.class_id] << "\""
        << ",\"confidence\":" << d.confidence
        << ",\"bbox_xyxy\":[" << d.x1 << "," << d.y1 << "," << d.x2 << ","
        << d.y2 << "]"
        << ",\"centroid_xy\":[" << d.cx << "," << d.cy << "]"
        << ",\"area_px\":" << d.area_px
        << ",\"track_id\":" << d.track_id
        << ",\"is_new_unique\":" << (d.is_new_unique ? "true" : "false") << "}";
  }
  out << "]}";
  return out.str();
}

}  // namespace kv260::stream

#include "ViconSource.h"

#include <chrono>
#include <stdexcept>
#include <utility>

#if LED_VDIS_HAS_VICON
#include <DataStreamClient.h>
#endif

namespace vdis {

ViconSource::ViconSource(std::string host, std::string rigidBody,
                         const std::size_t filterWindow)
    : host_(std::move(host)),
      rigidBody_(std::move(rigidBody)),
      filter_(filterWindow) {}

ViconSource::~ViconSource() { stop(); }

void ViconSource::start() {
#if !LED_VDIS_HAS_VICON
  throw std::runtime_error(
      "This executable was built without Vicon DataStream SDK support. "
      "Reconfigure with -DVICON_DATASTREAM_SDK_DIR=... or use --simulate.");
#else
  if (running_.exchange(true)) {
    return;
  }
  worker_ = std::thread(&ViconSource::run, this);
#endif
}

void ViconSource::stop() {
  running_.store(false);
  if (worker_.joinable()) {
    worker_.join();
  }
}

std::optional<Vec3> ViconSource::latestPosition() const {
  std::scoped_lock lock(mutex_);
  return latest_;
}

std::string ViconSource::lastError() const {
  std::scoped_lock lock(mutex_);
  return error_;
}

void ViconSource::setError(std::string error) {
  std::scoped_lock lock(mutex_);
  error_ = std::move(error);
}

void ViconSource::run() {
#if LED_VDIS_HAS_VICON
  using namespace ViconDataStreamSDK::CPP;
  Client client;

  while (running_.load() && !client.IsConnected().Connected) {
    client.Connect(host_);
    if (!client.IsConnected().Connected) {
      setError("Waiting for Vicon DataStream server at " + host_ + ".");
      std::this_thread::sleep_for(std::chrono::seconds(1));
    }
  }
  if (!running_.load()) {
    return;
  }

  client.EnableSegmentData();
  client.SetStreamMode(StreamMode::ServerPush);
  setError({});

  std::string subjectName;
  std::string segmentName;
  while (running_.load()) {
    if (client.GetFrame().Result != Result::Success) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      continue;
    }

    if (subjectName.empty()) {
      const unsigned int subjectCount = client.GetSubjectCount().SubjectCount;
      for (unsigned int subjectIndex = 0; subjectIndex < subjectCount; ++subjectIndex) {
        const std::string candidateSubject =
            client.GetSubjectName(subjectIndex).SubjectName;
        if (candidateSubject == rigidBody_) {
          subjectName = candidateSubject;
          segmentName = client.GetSubjectRootSegmentName(subjectName).SegmentName;
          break;
        }
        const unsigned int segmentCount =
            client.GetSegmentCount(candidateSubject).SegmentCount;
        for (unsigned int segmentIndex = 0; segmentIndex < segmentCount;
             ++segmentIndex) {
          const std::string candidateSegment =
              client.GetSegmentName(candidateSubject, segmentIndex).SegmentName;
          if (candidateSegment == rigidBody_) {
            subjectName = candidateSubject;
            segmentName = candidateSegment;
            break;
          }
        }
        if (!subjectName.empty()) {
          break;
        }
      }
      if (subjectName.empty()) {
        setError("Rigid body was not found as a Vicon Subject or Segment: " +
                 rigidBody_);
        continue;
      }
      setError({});
    }

    const auto translation =
        client.GetSegmentGlobalTranslation(subjectName, segmentName);
    if (translation.Result != Result::Success || translation.Occluded) {
      continue;
    }
    const Vec3 raw{translation.Translation[0], translation.Translation[1],
                   translation.Translation[2]};
    const Vec3 filtered = filter_.push(raw);
    {
      std::scoped_lock lock(mutex_);
      latest_ = filtered;
      error_.clear();
    }
  }
  if (client.IsConnected().Connected) {
    client.Disconnect();
  }
#endif
}

}  // namespace vdis

/**
 * @file    DrawPMTwaveforms.cpp
 * @brief   Draws all waveforms in the events.
 * @author  Gianluca Petrillo (petrillo@slac.stanford.edu)
 * @date    March 8, 2022
 * 
 * The configuration requires:
 *  * `analysis` table configuring the job
 * 
 * Run the executable with no parameters for FHiCL configuration description
 * 
 */

// SBN code
#include "icarusalg/Utilities/ROOTutils.h" // util::ROOT::TDirectoryChanger
#include "icarusalg/Utilities/StandardSelectorFor.h"
#include "icarusalg/gallery/helpers/C++/expandInputFiles.h"
#include "sbnobj/ICARUS/PMT/Data/WaveformBaseline.h"

// LArSoft
// - data products
#include "lardataobj/RawData/TriggerData.h" // raw::Trigger
#include "lardataobj/RawData/OpDetWaveform.h"
#include "lardataobj/Simulation/BeamGateInfo.h"
// - configuration
#include "larcorealg/Geometry/StandaloneBasicSetup.h"
// - utilities
#include "lardataalg/DetectorInfo/DetectorTimingTypes.h" // simulation_time, ...
#include "lardataalg/Utilities/intervals_fhicl.h" // nanoseconds from FHiCL
#include "lardataalg/Utilities/quantities/spacetime.h" // nanoseconds, ...
#include "lardataalg/Utilities/StatCollector.h"
#include "lardataalg/Utilities/MultipleChoiceSelection.h"
#include "larcorealg/CoreUtils/enumerate.h"
#include "larcorealg/CoreUtils/counter.h"

// gallery/canvas
#include "gallery/Event.h"
#include "canvas/Persistency/Provenance/EventID.h"
#include "canvas/Persistency/Common/Assns.h"
#include "canvas/Persistency/Common/Ptr.h"
#include "canvas/Utilities/InputTag.h"
#include "messagefacility/MessageLogger/MessageLogger.h"
#include "fhiclcpp/types/OptionalDelegatedParameter.h"
#include "fhiclcpp/types/OptionalSequence.h"
#include "fhiclcpp/types/Table.h"
#include "fhiclcpp/types/Sequence.h"
#include "fhiclcpp/types/TableAs.h"
#include "fhiclcpp/types/OptionalAtom.h"
#include "fhiclcpp/types/Atom.h"
#include "fhiclcpp/ParameterSet.h"

// ROOT
#include "TCanvas.h"
#include "TFile.h"
#include "TDirectory.h"
#include "TDirectoryFile.h"
#include "TH1.h"
#include "TGraph.h"
#include "TLine.h"
#include "TROOT.h" // gROOT

// C/C++/ standard and Boost libraries
#include <boost/program_options.hpp>
#include <string>
#include <numeric> // std::reduce(), std::transform_reduce()
#include <vector>
#include <set>
#include <map>
#include <optional>
#include <memory> // std::make_unique()
#include <fstream> // std::ifstream
#include <iostream> // std::cerr, std::endl
#include <iomanip> // std::quoted
#include <limits>
#include <type_traits> // std::void_t
#include <variant>
#include <cmath> // std::round()
#include <cstdlib> // std::strtol()


#if !defined(__CLING__)
// // these are needed in the main() function
#include <algorithm> // std::copy()
#include <iterator> // std::back_inserter()
#endif // !__CLING__


using namespace util::quantities::time_literals;

using optical_time = detinfo::timescales::optical_time;


// -----------------------------------------------------------------------------
// ---  Utilities
// -----------------------------------------------------------------------------

// --- BEGIN -- Simple numeric algorithms --------------------------------------
namespace {
  
  /// Collects statistics, minimum and maximum, with reduced interface.
  template <typename T, typename W = T>
  class StatCollectorWithMinMaxAndMedian
    : public lar::util::StatCollector<T,W>, public lar::util::MinMaxCollector<T>
  {
    std::vector<T> fData; // weights are ignored
    
      public:
    
    using Data_t = T;
    using Weight_t = W;
    using StatCollector_t = lar::util::StatCollector<Data_t, Weight_t>;
    using MinMaxCollector_t = lar::util::MinMaxCollector<Data_t>;
    
    void add(Data_t value, Weight_t weight = { 1 })
      {
        StatCollector_t::add(value, weight);
        MinMaxCollector_t::add(value);
        fData.push_back(value);
      }
    
    void clear()
      { StatCollector_t::clear(); MinMaxCollector_t::clear(); fData.clear(); }
    
    Data_t median() { return extractMedian(fData); }
    
    Data_t median() const
      { std::vector<Data_t> data{ fData }; return extractMedian(data); }
    
      private:
    Data_t extractMedian(std::vector<Data_t>& data) const
      {
        std::sort(data.begin(), data.end());
        std::size_t const middle = data.size()/2;
        return (data.size() % 2 == 0) // deliberately throws if no data
          ? (data.at(middle - 1) + data.at(middle)) / 2: data.at(middle);
      }
    
  }; // StatCollectorWithMinMaxAndMedian()
  
  
  template <typename Iter>
  auto median(Iter begin, Iter end) {
    
    using value_type = typename Iter::value_type;
    
    // need a copy of the data to be sorted:
    std::vector<value_type> data { begin, end };
    auto const middle = data.begin() + data.size() / 2;
    std::nth_element(data.begin(), middle, data.end());
    return *middle;
    
  } // median


  template <typename T, typename Iter>
  auto sum(Iter begin, Iter end)
    { return std::reduce(begin, end, T{}); }

  template <typename Iter>
  auto sum(Iter begin, Iter end)
    { return sum<typename Iter::value_type>(begin, end); }


  template <typename T, typename Iter>
  auto sumsq(Iter begin, Iter end)
    { return std::transform_reduce(begin, end, begin, T{}); }

  template <typename Iter>
  auto sumsq(Iter begin, Iter end)
    { return sumsq<typename Iter::value_type>(begin, end); }


  template <typename T, typename Iter>
  std::pair<T, T> averageAndVariance(Iter begin, Iter end) {
    T const N = std::distance(begin, end);
    T const average = sum<T>(begin, end)/N;
    return { average, sumsq<T>(begin, end)/N - average * average };
  } // averageAndVariance()
  
  template <typename Iter>
  auto averageAndVariance(Iter begin, Iter end)
    { return averageAndVariance<typename Iter::value_type>(begin, end); }
  
} // local namespace


// -----------------------------------------------------------------------------
template <typename T>
class ValueRange {
    public:
  using value_type = T;
  using boundary_type = std::optional<value_type>;
  
  struct NoLimit_t {};
  static constexpr NoLimit_t no_limit {};
  
  ValueRange(
    std::optional<value_type> lower = std::nullopt,
    std::optional<value_type> upper = std::nullopt
    )
    : fLower(lower), fUpper{ upper } {}
  template <typename U>
  ValueRange(ValueRange<U> const& from)
    : ValueRange{ boundary_type{ from.lower() }, boundary_type{ from.upper() }}
    {}
  
  std::optional<value_type> lower() const { return fLower; }
  std::optional<value_type> upper() const { return fUpper; }
  
  /// Returns whether `v` is contained in this range.
  bool contains(value_type v) const
    { return (!fLower || (v >= *fLower)) && (!fUpper || (v < *fUpper)); }
  
  template <typename U>
  bool before(ValueRange<U> const& other) const
    { return fUpper && other.fLower && (*fUpper <= *(other.fLower)); }
  
  template <typename U>
  bool after(ValueRange<U> const& other) const
    { return other.before(*this); }
  
  template <typename U>
  bool overlaps(ValueRange<U> const& other) const
    { return !before(other) && !after(other); }
  
    private:
  boundary_type fLower, fUpper;
  
}; // ValueRange

template <typename T>
std::ostream& operator<< (std::ostream& out, ValueRange<T> const& range) {
  if (range.lower() && range.upper())
    out << "[ " << *(range.lower()) << " ; " << *(range.upper()) << " [";
  else if (range.lower())
    out << " [ " << *(range.lower()) << " ... ]";
  else if (range.upper())
    out << " [ ... " << *(range.upper()) << " [";
  else out << "{ any }";
  return out;
} // operator<< (ValueRange)

// --- END ---- Simple numeric algorithms --------------------------------------


/// Lookup of settings by channel number.
template <typename Setting>
class HWSettingMap {
    public:
  using Setting_t = Setting; ///< Type held by this setting map.
  
  /// Returns whether a value is available.
  bool contains(raw::Channel_t channel) const
    { return fValues.find(channel) != fValues.end(); } // C++20: `contains()`
  
  /// Returns the value for the specified `channel`.
  /// @throw std::out_of_range if not found
  Setting_t const& operator() (raw::Channel_t channel) const
    { return fValues.at(channel); }
  
  /// Returns a copy of the value for the specified `channel`, or `defVal`.
  Setting_t operator() (raw::Channel_t channel, Setting_t defVal) const
    {
      auto const it = fValues.find(channel);
      return (it == fValues.end())? defVal: it->second;
    }
  
  /// Returns a pointer to the value for the specified `channel` or `nullptr`.
  Setting_t const* get(raw::Channel_t channel) const
    {
      auto const it = fValues.find(channel);
      return (it == fValues.end())? nullptr: &(it->second);
    }
  
  /// Sets or replaces a `value` for `channel`.
  void set(raw::Channel_t channel, Setting_t value)
    { fValues[channel] = std::move(value); }
  
    private:
  
  std::map<raw::Channel_t, Setting_t> fValues; ///< All settings.
  
}; // HWSettingMap<>


namespace {
  template <typename Dest, typename Src>
  Dest& append(Dest& dest, Src&& src)
    {
      static_assert(std::is_rvalue_reference_v<Src&&>, "src must be a R-value");
      dest.insert(end(dest),
        std::move_iterator{ begin(src) }, std::move_iterator{ end(src) });
      return dest;
    }
} // local namespace


/// Input source specification.
struct InputSpec_t {
  using Index_t = std::size_t;
  
  static constexpr Index_t NoIndex = std::numeric_limits<Index_t>::max();
  
  std::string inputFile;
  Index_t index = NoIndex;
  
  bool hasIndex() const { return index != NoIndex; }
  
}; // InputSpec_t


// --- BEGIN -- FHiCL interfaces -----------------------------------------------
template <typename T>
struct ValueRangeFHiCL {
  using value_type = T;
  
  fhicl::OptionalAtom<value_type> Lower
    { fhicl::Name{ "Lower" }, fhicl::Comment{ "lower limit (included)" } };
  fhicl::OptionalAtom<value_type> Upper
    { fhicl::Name{ "Upper" }, fhicl::Comment{ "upper limit (excluded)" } };
    
}; // ValueRangeFHiCL

template <typename Q>
std::enable_if_t< // make sure that Q is a time point
  (
    util::quantities::concepts::is_point<Q>::value
    && Q::template category_compatible_with<util::quantities::points::microsecond>()
  ),
  ValueRange<optical_time>
  >
convert(ValueRangeFHiCL<Q> const& config)
  { return ValueRange<optical_time>{ config.Lower(), config.Upper() }; }

ValueRange<double> convert(ValueRangeFHiCL<double> const& config)
  { return ValueRange<double>{ config.Lower(), config.Upper() }; }


// --- END ---- FHiCL interfaces -----------------------------------------------


// -----------------------------------------------------------------------------
// ---  algorithm classes
// -----------------------------------------------------------------------------

struct BaselineInfo_t {
  struct RangeStats_t {
    double baseline; ///< The value chosen as representative of baseline.
    unsigned int nSamples = 0; ///< Number of samples in the range.
    double average; ///< Average of samples in the range.
    double variance; ///< Variance of samples in the range.
    double median; ///< Median of samples in the range.
  };
  
  static constexpr double NoBaseline = std::numeric_limits<double>::lowest();
  RangeStats_t estimate; ///< Our best estimate.
  RangeStats_t regionA; ///< First partial of the most trusted region.
  RangeStats_t regionB; ///< Second partial of the most trusted region.
  RangeStats_t regionE; ///< Contol region.
  double const& baseline = estimate.baseline; ///< Best baseline estimate.
  double baselineAverage; ///< Average baseline of trusted and control region.
  double RMS; ///< Baseline RMS.
}; // BaselineInfo_t


// -----------------------------------------------------------------------------
// Event loop helpers
//

template <typename T>
constexpr T cappedSum(T a, T b, T cap = std::numeric_limits<T>::max()) {
  static_assert(std::is_unsigned_v<T>, "Only unsigned types are supported.");
  return (b >= cap) || (cap - b > a)? a + b: cap;
}

/// Use an implementation in `for(gallery::Event const& event: eventIteration)`.
class EventIteration {
  
    public:
  
  class IterationManager {
    
      public:
    using Event_t = gallery::Event; // alias
    
    virtual ~IterationManager() = default;
    
    bool restart();
    
    /// Returns whether there is a next one or not.
    bool next();
    
    /// Returns the current event.
    Event_t const& event() const { return doEvent(); }
    
      protected:
    
    std::size_t currentIndex() const { return fCurrentIndex; }
    
    IterationManager(
      std::size_t maxEvents = std::numeric_limits<std::size_t>::max(),
      std::size_t skip = 0
      ): fBeginIndex{ skip }, fEndIndex{ cappedSum(fBeginIndex, maxEvents) }
      { assert(fBeginIndex <= fEndIndex); }
  
    /// Sets the event to the next event and increases the counter.
    bool fetchNext();
    
    // --- BEGIN ---  Virtual interface  -----------------------------------------
    
    /// Prepares the first event and returns whether it was successful.
    virtual bool doRestart() = 0;
    
    /// Prepares the next event and returns whether that was successful.
    virtual bool doNext() = 0;
    
    /// Returns a pointer to the current event.
    virtual Event_t const& doEvent() const = 0;
    
    // ---- END ----  Virtual interface  -----------------------------------------
      
      private:
    std::size_t const fBeginIndex = 0;
    std::size_t const fEndIndex = std::numeric_limits<std::size_t>::max();
    std::size_t fCurrentIndex = 0; ///< The count of the next event to be delivered.
  
  }; // IterationManager
  
  // this is not an independent iterator: it does depend on the "container".
  class Iterator {
    std::shared_ptr<IterationManager> fManager;
    
    void make_end() { fManager = nullptr; }
    
      public:
    using value_type = IterationManager::Event_t;
    using difference_type = std::ptrdiff_t;
    using reference = value_type const&;
    using pointer = value_type const*;
    using iterator_category = std::input_iterator_tag;
    
    Iterator() = default;
    Iterator(std::shared_ptr<IterationManager> manager)
      : fManager{ std::move(manager) }
      { if (!fManager->restart()) make_end(); }
    
    Iterator& operator++ ()
      { if (fManager && !fManager->next()) make_end(); return *this; }
    
    // Operation `++it` does not require any copy of `it` to be dereferentiable
    // or in the range of `operator ==`. Operation `it++` returns a copy of `it`
    // (before increment), so that copy also does not need to satisfy those
    // requirements after the increment has happened. Here `it++` returns an
    // end iterator; it is confusing, but forking the iterator would mean to
    // create a new manager, which we just don't want to try to support.
    Iterator operator++ (int) { ++*this; return {}; }
    
    reference operator* () const { return fManager->event(); }
    pointer operator-> () const { return &(fManager->event()); }
    
    bool operator== (Iterator const& other) const
      { return fManager == other.fManager; }
    bool operator!= (Iterator const& other) const
      { return fManager != other.fManager; }
    
  }; // Iterator
  
  EventIteration(std::unique_ptr<IterationManager> manager = {})
    : fManager{ std::move(manager) } {}
  
  operator bool() const { return bool(fManager); }
  bool operator! () const { return !*this; }
  
  Iterator begin() { return Iterator{ fManager }; }
  Iterator end() { return Iterator{}; }
  
    private:
  std::shared_ptr<IterationManager> fManager; // Hidden polymorphic behavior
  
}; // EventIteration

template <typename IterManager, typename... Args>
EventIteration iterate(Args&&... args)
  { return { std::make_unique<IterManager>(std::forward<Args>(args)...) }; }


bool EventIteration::IterationManager::restart() {
  mf::LogTrace{ "DrawPMTwaveforms" }
    << "EventIteration::IterationManager::restart():"
    " resetting counter and skipping " << fBeginIndex << " events";
  
  fCurrentIndex = 0;
  
  if (fBeginIndex >= fEndIndex) return false;
  if (!doRestart()) return false;
  
  while (currentIndex() < fBeginIndex) { // skip events if needed
    if (!fetchNext()) return false;
  }
  
  return true;
}

bool EventIteration::IterationManager::fetchNext() {
  if (!doNext()) return false;
  ++fCurrentIndex;
  return true;
} // EventIteration::IterationManager::fetchNext()

bool EventIteration::IterationManager::next() {
  
  mf::LogTrace{ "DrawPMTwaveforms" }
    << "EventIteration::IterationManager::next(): index range "
    << fBeginIndex << " to " << fEndIndex << ", " << currentIndex()
    << " at call";
  
  if (currentIndex() + 1 >= fEndIndex) return false;
  
  return fetchNext();
} // EventIteration::IterationManager::next()


class PreemptiveOstreamSilencer {
  
  std::ostream* fStream;
  std::streambuf* fBuffer;
  
    public:
  PreemptiveOstreamSilencer(std::ostream& stream)
    : fStream{ &stream }, fBuffer{ fStream->rdbuf(nullptr) } {}
  ~PreemptiveOstreamSilencer() { restore(); }
  
  void restore() { if (fBuffer) { fStream->rdbuf(fBuffer); fBuffer = nullptr; } }
  
}; // PreemptiveOstreamSilencer


class InputListReader: public EventIteration::IterationManager {
    protected:
  using EventIteration::IterationManager::IterationManager;
  
  std::vector<std::string> toFileList(std::vector<InputSpec_t> const& inputList)
    {
      std::vector<std::string> fileList;
      fileList.reserve(inputList.size());
      for (InputSpec_t const& spec: inputList) fileList.push_back(spec.inputFile);
      return fileList;
    } // toFileList()

}; // InputListReader



class FileListReader: private PreemptiveOstreamSilencer, public InputListReader {
  
    public:
  
  FileListReader(
    std::vector<InputSpec_t> const& inputList,
    std::size_t maxEvents = std::numeric_limits<std::size_t>::max(),
    std::size_t skip = 0
    )
    : PreemptiveOstreamSilencer{ std::cout }
    , InputListReader{ maxEvents, skip }, fEvent{ toFileList(inputList) }
    { PreemptiveOstreamSilencer::restore(); }
  
    protected:
  
  virtual bool doRestart() override
    {
      PreemptiveOstreamSilencer const muteCout{ std::cout };
      fEvent.toBegin();
      return !fEvent.atEnd();
    }
  
  virtual bool doNext() override
    {
      PreemptiveOstreamSilencer const muteCout{ std::cout };
      fEvent.next();
      mf::LogTrace{ "DrawPMTwaveforms" }
        << "\nFileListReader::doNext(): after next(), event "
        << (fEvent.eventEntry() + 1) << " / " << fEvent.numberOfEventsInFile()
        << " of file #" << fEvent.fileEntry() << (fEvent.atEnd()? " (end)": "");
      return !fEvent.atEnd();
    }
  
    private:
  Event_t fEvent;
  
  virtual Event_t const& doEvent() const override { return fEvent; }
  
}; // FileListReader


class EventPickingReader: public FileListReader {
  
    public:
  
  EventPickingReader(
    std::vector<InputSpec_t> const& inputList,
    std::set<art::EventID> eventList,
    std::size_t maxEvents = std::numeric_limits<std::size_t>::max(),
    std::size_t skip = 0
    )
    : FileListReader{ inputList, maxEvents, skip }
    , fRemainingEvents{ std::move(eventList) }
    {}
  
  /// Prints a summary of the events that were not found.
  ~EventPickingReader()
    {
      if (fRemainingEvents.empty()) return;
      mf::LogWarning log("runAnalysis");
      log << fRemainingEvents.size() << " of the requested events were not found:";
      for (art::EventID const& eventID: fRemainingEvents)
        log << "\n  " << eventID;
    }
  
    private:
  
  std::set<art::EventID> fRemainingEvents;
  
  virtual bool doRestart() override
    {
      if (fRemainingEvents.empty()) return false;
      if (!FileListReader::doRestart()) return false;
      return consumeEventID()? true: doNext();
    }
  
  virtual bool doNext() override
    {
      if (fRemainingEvents.empty()) return false;
      do {
        if (!FileListReader::doNext()) return false;
      } while(!consumeEventID());
      return true;
    }
  
  bool consumeEventID()
    {
      auto const it = fRemainingEvents.find(event().eventAuxiliary().eventID());
      if (it == fRemainingEvents.end()) return false;
      fRemainingEvents.erase(it);
      return true;
    }
  
}; // EventPickingReader


/// Reads one event per file specification.
class EventSeekingReader: public InputListReader {
  
    public:
  
  EventSeekingReader(
    std::vector<InputSpec_t> inputList,
    std::size_t maxEvents = std::numeric_limits<std::size_t>::max(),
    std::size_t skip = 0
    )
    : InputListReader{ maxEvents, skip }
    , fInputList(inputList.begin(), inputList.end())
    {}
  
    private:
  
  std::vector<InputSpec_t> const fInputList;
  std::vector<InputSpec_t>::const_iterator itNextInput;
  
  std::optional<Event_t> fEvent;
  
  virtual bool doRestart() override
    { itNextInput = fInputList.begin(); return fetchNext(); }
  
  virtual bool doNext() override { return fetchNext(); }
  
  virtual Event_t const& doEvent() const override { return fEvent.value(); }
  
  bool fetchNext()
    {
      if (itNextInput == fInputList.end()) return false;
      PreemptiveOstreamSilencer const muteCout{ std::cout };
      loadNextFile();
      assert(fEvent->fileEntry() == std::distance(fInputList.begin(), itNextInput));
      std::size_t const index = (itNextInput++)->index;
      skipEntries(index);
      return fEvent->eventEntry() == index;
    }
  
  bool skipEntries(std::size_t n)
    {
      assert(fEvent);
      bool const toEOF
        = (fEvent->eventEntry() + n >= fEvent->numberOfEventsInFile());
      while (n-- > 0) fEvent->next();
      return toEOF;
    }

  void loadNextFile()
    {
      if (itNextInput == fInputList.begin()) { // haven't (re)started yet
        if (fEvent) fEvent->toBegin();
        else fEvent.emplace(toFileList(fInputList));
      }
      else {
        assert(fEvent);
        if (!skipEntries(fEvent->numberOfEventsInFile() - fEvent->eventEntry()))
          throw std::logic_error{ "loadNextFile() did not get to EOF" };
      }
    }

  bool isValidLocator(InputSpec_t const& spec) const
    { return !spec.inputFile.empty() && spec.hasIndex(); }
  
}; // EventSeekingReader


// -----------------------------------------------------------------------------
//  BaselineEstimatorFromWaveformStart
//
class BaselineEstimatorFromWaveformStart {
    public:
  struct Config {
    unsigned int nSamples = 0;
  };
  
  BaselineEstimatorFromWaveformStart(Config config)
    : fConfig { std::move(config) }
    {}
  
  BaselineInfo_t estimate(raw::OpDetWaveform const& waveform) const;
  
    private:
  Config fConfig;
  
}; // class BaselineEstimatorFromWaveformStart


auto BaselineEstimatorFromWaveformStart::estimate
  (raw::OpDetWaveform const& waveform) const -> BaselineInfo_t
{
  BaselineInfo_t info;
  
  auto const extractBaselineStatistics
    = [](auto begin, auto end) -> BaselineInfo_t::RangeStats_t
    {
      BaselineInfo_t::RangeStats_t stats;
      stats.nSamples = std::distance(begin, end);
      std::tie(stats.average, stats.variance)
        = averageAndVariance<double>(begin, end);
      stats.median = median(begin, end);
      return stats;
    };
  
  // we choose the average as estimation of baseline here
  double const (BaselineInfo_t::RangeStats_t::*baseline)
    = &BaselineInfo_t::RangeStats_t::average;
  
  std::vector<double> const data { waveform.begin(), waveform.end() };

  std::size_t nSamples = std::min<std::size_t>(fConfig.nSamples, data.size());
  assert(nSamples > 0);
  
  auto const start = data.begin();
  auto const middle = start + nSamples / 2;
  auto const stop = middle + nSamples / 2; // make it even
  
  info.regionA = extractBaselineStatistics(start, middle);
  info.regionA.baseline = info.regionA.*baseline;
  info.regionB = extractBaselineStatistics(middle, stop);
  info.regionB.baseline = info.regionB.*baseline;
  
  info.estimate.baseline = (info.regionA.baseline + info.regionB.baseline) / 2.0;
  info.estimate.nSamples = (info.regionA.nSamples + info.regionB.nSamples) / 2.0;
  info.estimate.average = (info.regionA.average + info.regionB.average) / 2.0;
  info.estimate.variance = (info.regionA.variance + info.regionB.variance) / 2.0;
  info.estimate.median = median(start, stop);
  
  info.RMS
    = (info.estimate.variance > 0.0)? std::sqrt(info.estimate.variance): 1.0;
  
  info.baselineAverage = info.baseline;

  return info;
} // BaselineEstimatorFromWaveformStart::estimate()


// -----------------------------------------------------------------------------
//  BaselineFromAssociation
//
class AssociatedBaseline {
    
    public:
  /// Default constructor: empty cache.
  AssociatedBaseline() = default;
  
  /// Initializes the baseline cache from associations or collection.
  template <typename Event>
  AssociatedBaseline(Event const& event, art::InputTag const& tag)
    { fromDataProduct(event, tag); }
  
  /// Initializes the baseline cache from a parallel-data collection product.
  template <typename Event>
  void fromCollection(Event const& event, art::InputTag const& tag);
  
  /// Initializes the baseline cache from associations to waveforms.
  template <typename Event>
  void fromAssociations(Event const& event, art::InputTag const& tag);

  /// Initializes the baseline cache from associations or collection.
  template <typename Event>
  void fromDataProduct(Event const& event, art::InputTag const& tag);
  
  /// Returns a pointer to the baseline associated to the specified waveform.
  icarus::WaveformBaseline const* baselinePtr(std::size_t index) const
    { return (index < fBaselines.size())? fBaselines[index]: nullptr; }
  
  /// Returns the baseline associated to the specified waveform.
  /// @throw std::out_of_range if not present
  icarus::WaveformBaseline const& baselineOf(std::size_t index) const;
  
    private:
  /// Cached pointers to baselines, by waveform index.
  std::vector<icarus::WaveformBaseline const*> fBaselines;
  
}; // AssociatedBaseline


template <typename Event>
void AssociatedBaseline::fromCollection
  (Event const& event, art::InputTag const& tag)
{
  fBaselines.clear();
  auto const& baselines
    = event.template getProduct<std::vector<icarus::WaveformBaseline>>(tag);
  fBaselines.reserve(baselines.size());
  for (icarus::WaveformBaseline const& baseline: baselines)
    fBaselines.push_back(&baseline);
} // AssociatedBaseline::fromCollection()

template <typename Event>
void AssociatedBaseline::fromAssociations
  (Event const& event, art::InputTag const& tag)
{
  fBaselines.clear();
  auto const& assns
    = event.template getProduct<art::Assns<raw::OpDetWaveform, icarus::WaveformBaseline>>
    (tag);
  
  fBaselines.reserve(assns.size());
  for (auto const& [ waveformPtr, baselinePtr ]: assns) {
    std::size_t const index = waveformPtr.key();
    if (fBaselines.size() <= index) fBaselines.resize(index + 1, nullptr);
    if (baselinePtr) fBaselines[index] = baselinePtr.get();
  }
  
} // AssociatedBaseline::fromAssociations()

template <typename Event>
void AssociatedBaseline::fromDataProduct(Event const& event, art::InputTag const& tag) {
  // look among the association tags whether any matches `tag`
  for (art::InputTag const& prodTag
    : event.template getInputTags<art::Assns<raw::OpDetWaveform, icarus::WaveformBaseline>>()
  ) {
    if (!tag.process().empty() && (tag != prodTag)) continue;
    else if (tag.label() != prodTag.label()) continue;
    else if (tag.instance() != prodTag.instance()) continue;
    fromAssociations(event, tag);
    return;
  }
  fromCollection(event, tag);
} // AssociatedBaseline::fromDataProduct()


icarus::WaveformBaseline const& AssociatedBaseline::baselineOf
  (std::size_t index) const
{
  icarus::WaveformBaseline const* ptr = baselinePtr(index);
  if (ptr) return *ptr;
  throw std::out_of_range{
    "Baseline for waveform #" + std::to_string(index) + " not available"
    };
}


class BaselineFromAssociation {
    public:
  struct Config {
    art::InputTag assnsTag;
  };
  
  BaselineFromAssociation(Config config): fConfig { std::move(config) } {}
  
  template <typename Event>
  void setup(Event const& event);
  
  float estimate(std::size_t iWaveform) const
    { return fBaselines.baselineOf(iWaveform).baseline(); }
  
    private:
  Config fConfig;
  
  art::EventID fCachedID;
  AssociatedBaseline fBaselines;
  
}; // class BaselineFromAssociation


template <typename Event>
void BaselineFromAssociation::setup(Event const& event) {
  auto newID = event.eventAuxiliary().eventID();
  if (fCachedID == newID) return; // already in cache
  fBaselines.fromDataProduct(event, fConfig.assnsTag);
  fCachedID = std::move(newID);
}


// -----------------------------------------------------------------------------

/**
 * @brief Produces plots. Aaah!
 * 
 * Algorithm workflow:
 * 
 * 1. construction
 * 2. `setup()`
 * 3. `prepare()`
 * 4. for each event:
 *     1. `analyze()`
 * 5. `finish()`
 * 
 */
class DrawPMTwaveforms {
  
  using microsecond = util::quantities::points::microsecond;
  
  using microseconds = util::quantities::intervals::microseconds;
  using nanoseconds = util::quantities::intervals::nanoseconds;
  
  /// Data structure with all the configuration.
  struct AlgorithmConfiguration {
    
    struct BaselineConfig {
      struct FromWaveformStartParams_t {
        unsigned int nSamples = 0;
      };
      
      bool subtract = false;
      
      std::variant<
        std::monostate, // for unset baseline
        BaselineEstimatorFromWaveformStart::Config,
        BaselineFromAssociation::Config
        > source;
      
      bool doPrint = false; ///< Whether to print the value on screen.
      
      constexpr bool hasBaselines()
        const { return !std::holds_alternative<std::monostate>(source); }
      constexpr bool needBaselines() const { return subtract || doPrint; }
      
    }; // BaselineConfig
    
    
    
    art::InputTag waveformTag { "daqPMT" };
    
    art::InputTag triggerTag { "daqTrigger" };
    
    unsigned int nChannels { 360U };
    
    BaselineConfig baseline;
    
    /// Override whether to have all plots on the same ADC scale or not.
    std::optional<bool> sharedADCrange;
    std::vector<ValueRange<optical_time>> plotTimes;
    
    /// Relative threshold under baseline to be drawn.
    std::optional<raw::ADC_Count_t> relThreshold;
    
    /// Configured baselines per channel.
    HWSettingMap<raw::ADC_Count_t> readoutBaselines;
    /// Configured thresholds per channel.
    HWSettingMap<raw::ADC_Count_t> readoutThresholds;
    
    float staggerFraction = 0.0;
    
    nanoseconds tickDuration;
    
  }; // AlgorithmConfiguration
  
  
  // --- BEGIN -- Data members -------------------------------------------------
  
  // ----- BEGIN -- Configuration ----------------------------------------------
  
  /// Complete configuration of the algorithm.
  AlgorithmConfiguration const fConfig;
  
  // ----- END -- Configuration ------------------------------------------------
  
  // ----- BEGIN -- Setup ------------------------------------------------------
  TDirectory* fDestDir = nullptr; ///< ROOT directory where to write the plots.
  
  // ----- END -- Setup --------------------------------------------------------

  
  // ----- BEGIN -- Plots ------------------------------------------------------
  
  // ----- END -- Plots --------------------------------------------------------
  
  /// Total number of processed events.
  unsigned int fNEvents { 0U };
  
  // --- END -- Data members ---------------------------------------------------
  
    public:
  
  /// Name of the recommended configuration table for this algorithm.
  static std::string const ConfigurationKey;
  
  struct FHiCLconfig {
    
    using Name = fhicl::Name;
    using Comment = fhicl::Comment;
    
    using microseconds = util::quantities::intervals::microseconds;
    using nanosecond = util::quantities::points::nanosecond;
    
    
    struct BaselineOptions_t {
      fhicl::Atom<bool> SubtractBaseline {
        Name{ "SubtractBaseline" },
        Comment{ "subtract the baseline from the waveforms" },
        false // default
        };
      
      fhicl::OptionalAtom<art::InputTag> BaselineTag {
        Name{ "BaselineTag" },
        Comment{ "obtain the baselines from the specified association" }
        };
      
      fhicl::OptionalAtom<unsigned int> EstimationSamples {
        Name{ "EstimationSamples" },
        Comment{ "number of samples at the beginning of the waveform for baseline estimation" }
        };
      
      fhicl::Atom<bool> PrintBaseline {
        Name{ "PrintBaseline" },
        Comment{ "prints the baseline on screen for each channel and plot." },
        false
        };
    }; // BaselineOptions_t
    
    
    struct ReadoutSettings_t {
      fhicl::Atom<raw::Channel_t> Channel {
        Name{ "Channel" },
        Comment{ "ID of the channel these settings are applied to" }
        };
      fhicl::OptionalAtom<raw::ADC_Count_t> Baseline {
        Name{ "Baseline" },
        Comment{ "readout waveform baseline, in ADC counts" }
        };
      fhicl::OptionalAtom<raw::ADC_Count_t> Threshold {
        Name{ "Threshold" },
        Comment{ "LVDS discrimination threshold, in ADC counts" }
        };
      fhicl::OptionalAtom<int> BoardChannel {
        Name{ "BoardChannel" },
        Comment{ "Channel within the readout board (unused)" }
        };
      fhicl::OptionalAtom<int> BoardNumber {
        Name{ "BoardNumber" },
        Comment{ "Readout board number (unused)" }
        };
    }; // ReadoutSettings_t
    
    
    fhicl::Atom<art::InputTag> WaveformTag {
      Name{ "WaveformTag" },
      Comment{ "input tag for PMT waveforms" },
      art::InputTag{ "daqPMT" }
      };
    
    fhicl::OptionalAtom<art::InputTag> TriggerTag {
      Name{ "TriggerTag" },
      Comment{ "input tag for global trigger" }
      };
    
    fhicl::Atom<unsigned int> Channels {
      Name{ "Channels" },
      Comment
        { "number of PMT channel to be analyzer (from 0 to this one excluded)" },
      360U
      };
    
    fhicl::Sequence<fhicl::TableAs<ValueRange<optical_time>, ValueRangeFHiCL<microsecond>>>
    TimeSlices {
      Name{ "TimeSlices" },
      Comment{ "include only waveforms with timestamp within this interval" },
      std::vector<ValueRange<optical_time>>{}
      };
    
    fhicl::OptionalTable<BaselineOptions_t> Baseline {
      Name{ "Baseline" },
      Comment{ "Options about the baseline estimation and subtraction" }
      };
    
    fhicl::OptionalAtom<bool> SharedADCrange {
      Name{ "SharedADCrange" },
      Comment{ "whether all plots in a screen will share the same ADC range" }
      };
    
    fhicl::OptionalSequence<fhicl::Table<ReadoutSettings_t>> ReadoutSettings {
      Name{ "ReadoutSettings" },
      Comment{ "Configured readout settings, per channel" },
      };
    
    fhicl::OptionalAtom<raw::ADC_Count_t> ShowThreshold {
      Name{ "ShowThreshold" },
      Comment{ "Shows a threshold level this lower than the baseline" }
      };
    
    fhicl::Atom<float> StaggerPlots {
      Name{ "StaggerPlots" },
      Comment
        { "displace plots from the grid by this fraction to resemble ICARUS PMT disposition" },
      0.0f // default
      };
    
    fhicl::Atom<nanoseconds> TickDuration {
      Name{ "TickDuration" },
      Comment{ "optical readout digitization tick duration" },
      2_ns
      };
    
  }; // FHiCLconfig
  
  using Parameters = fhicl::Table<FHiCLconfig>;
  
  
  /// Constructor: reads the configuration from the specified parameters set.
  DrawPMTwaveforms(Parameters const& config);
  
  
  /// Prints on `out` screen a configuration summary.
  static void printConfigurationHelp(std::ostream& out);
  
  
  /**
   * @brief Sets the algorithm up.
   * @param pDestDir ROOT output directory for the plots
   * @param clocksData detector clocks information (event-independent)
   * @param propsData detector properties information (event-independent)
   */
  void setup(TDirectory* pDestDir);
  
  /// Performs the initialization of the algorithm.
  void prepare();
  
  /// Processes a single event.
  template <typename Event>
  void analyze(Event const& event, art::EventID const& id);
  
  /// Completes and saves the plots.
  void finish();
  
  
  /// Prints the current configuration to the specified output stream.
  template <typename Stream>
  void printConfig(Stream&& out) const;
  
    private:
  
  /// Data associated to a waveform.
  struct WaveformInfo_t {
    static constexpr float NoHWSetting
      = std::numeric_limits<raw::ADC_Count_t>::lowest();
    static constexpr float NoBaseline = std::numeric_limits<float>::lowest();
    static constexpr float NoThreshold = std::numeric_limits<float>::lowest();
    static constexpr auto NoTime = std::numeric_limits<optical_time>::lowest();
    
    raw::OpDetWaveform const* waveform = nullptr;
    
    optical_time triggerTime = NoTime;
    optical_time beamGateTime = NoTime;
    nanoseconds beamGateWidth = 0.0_ns;
    
    float baseline = NoBaseline;
    float threshold = NoThreshold;
    
    raw::ADC_Count_t hwBaseline = NoHWSetting;
    raw::ADC_Count_t hwThreshold = NoHWSetting;
    
    operator bool() const { return bool(waveform); }
    bool operator!() const { return !waveform; }
    raw::OpDetWaveform const* operator->() const { return waveform; }
    static bool byChannel(WaveformInfo_t const& a, WaveformInfo_t const& b)
      { return a->ChannelNumber() < b->ChannelNumber(); }
    static bool byTime(WaveformInfo_t const& a, WaveformInfo_t const& b)
      { return a->TimeStamp() < b->TimeStamp(); }
  }; // WaveformInfo_t
  
  using Cluster_t = std::vector<WaveformInfo_t>;
  
  // --- BEGIN -- Configuration ------------------------------------------------
  
  AlgorithmConfiguration parseValidatedAlgorithmConfiguration
    (FHiCLconfig const& config);
  
  AlgorithmConfiguration parseValidatedAlgorithmConfiguration
    (fhicl::ParameterSet const& pset)
    { return parseValidatedAlgorithmConfiguration(Parameters{pset}()); }
  
  template <typename T>
  static void readParam
    (fhicl::ParameterSet const& pset, std::string const& key, T& var)
    { var = pset.get<T>(key); }
  
  // --- END -- Configuration --------------------------------------------------


  // --- BEGIN -- Analysis -----------------------------------------------------
  using BaselineEstimates_t = std::vector
    <std::pair<art::EventID, StatCollectorWithMinMaxAndMedian<double>>>;
  
  /// Variant type of the algorithm for baseline estimation.
  using BaselineEstimatorAlg_t = std::variant<
    std::monostate, // for unset baseline
    BaselineEstimatorFromWaveformStart,
    BaselineFromAssociation
    >;
  
  /// The best estimation for each channel so far.
  BaselineEstimates_t fBestBaselineEstimates;
  
  /// Algorithm for baseline estimation.
  BaselineEstimatorAlg_t fBaselineEstimator;
  
  /// Extracts baseline information from the specified `waveform`.
  BaselineInfo_t estimateBaselineFromStart(raw::OpDetWaveform const& waveform) const;
  
  /// Reads the baseline value from an association.
  BaselineInfo_t fetchBaseline(std::size_t iWaveform) const;
  
  // --- END ---- Analysis -----------------------------------------------------

  /// Returns a baseline algorithm variant based on the current configuration.
  BaselineEstimatorAlg_t makeBaselineEstimator() const;
  
  /// Produces a graph with the full content of the waveform.
  std::unique_ptr<TGraph> drawWaveform
    (WaveformInfo_t const& wf, art::EventID const& id) const;
  
  std::vector<Cluster_t> clusterWaveforms
    (std::vector<WaveformInfo_t> waveforms, microseconds duration) const;
  
  /// Returns the representative time of the cluster.
  optical_time clusterTime(Cluster_t const& waveforms) const;
  
  std::unique_ptr<TDirectory> plotWaveformCluster(
    Cluster_t const& cluster, art::EventID const& id, TDirectory& eventOutputDir
    ) const;
  
  /// Prints the average baselines of an event on screen.
  void printBaselines(BaselineEstimates_t const& baselines) const;
  

  /// Returns the waveforms grouped by channel range (30 each group).
  std::vector<Cluster_t> groupWaveformCluster(Cluster_t const& waveforms) const;

  /// Plots the full group of waveforms in a single canvas.
  std::unique_ptr<TCanvas> plotWaveformGroup(
    Cluster_t const& group, art::EventID const& id, optical_time time,
    TDirectory& clusterOutputDir
    ) const;

  /// Returns the lowest and highest channel number among the `waveforms`.
  static std::pair<raw::Channel_t, raw::Channel_t> channelRange
    (Cluster_t const& waveforms);
  
  /// Returns the duration of a waveform.
  auto length(raw::OpDetWaveform const& waveform) const
    { return waveform.size() * fConfig.tickDuration; }
  
  /// Returns the start time of a waveform.
  optical_time startTime(raw::OpDetWaveform const& waveform) const
    { return optical_time{ microsecond{ waveform.TimeStamp() } }; }
    
  /// Returns the time of the specified sample of a waveform.
  optical_time sampleTime
    (std::ptrdiff_t sampleIndex, raw::OpDetWaveform const& waveform) const
    { return startTime(waveform) + sampleIndex * fConfig.tickDuration; }
  
  /// Returns the time of end of a waveform.
  optical_time stopTime(raw::OpDetWaveform const& waveform) const
    { return sampleTime(waveform.size(), waveform); }
  
  /// Returns the time span of a waveform.
  ValueRange<optical_time> waveformTimeRange
    (raw::OpDetWaveform const& waveform) const
    {
      return
        ValueRange<optical_time>{ startTime(waveform), stopTime(waveform) };
    }
    
  
}; // DrawPMTwaveforms


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
std::string const DrawPMTwaveforms::ConfigurationKey { "analysis" };

// --- BEGIN -- Code to update -------------------------------------------------

DrawPMTwaveforms::DrawPMTwaveforms
  (Parameters const& config)
  : fConfig{ parseValidatedAlgorithmConfiguration(config()) }
  , fBaselineEstimator{ makeBaselineEstimator() }
  , fBestBaselineEstimates{ fConfig.nChannels }
  {}


auto DrawPMTwaveforms::parseValidatedAlgorithmConfiguration
  (FHiCLconfig const& config) -> AlgorithmConfiguration
{
  AlgorithmConfiguration algConfig;
  algConfig.waveformTag = config.WaveformTag();
  algConfig.triggerTag = config.TriggerTag().value_or(art::InputTag{});
  algConfig.nChannels = config.Channels();
  algConfig.plotTimes = config.TimeSlices();
  algConfig.staggerFraction = config.StaggerPlots();
  if (std::optional<FHiCLconfig::BaselineOptions_t> baselineOpts = config.Baseline()) {
    algConfig.baseline.subtract = baselineOpts->SubtractBaseline();
    algConfig.baseline.doPrint = baselineOpts->PrintBaseline();
    
    if (algConfig.baseline.needBaselines()) {
      if (baselineOpts->EstimationSamples().has_value()
        + baselineOpts->BaselineTag().has_value()
        != 1
      ) {
        throw std::runtime_error{ "Exactly one baseline source must be used." };
      }
      if (baselineOpts->EstimationSamples()) {
        algConfig.baseline.source = BaselineEstimatorFromWaveformStart::Config{
          /* .nSamples = */ baselineOpts->EstimationSamples().value()
          };
      }
      else if (baselineOpts->BaselineTag()) {
        algConfig.baseline.source = BaselineFromAssociation::Config{
          /* .assnsTag = */ baselineOpts->BaselineTag().value()
          };
      }
    }
  } // if baseline specs
  
  if (config.ShowThreshold()) {
    if (!algConfig.baseline.hasBaselines()) {
      throw std::runtime_error
        { "Baseline extraction must be set up to draw relative thresholds." };
    }
    algConfig.relThreshold = config.ShowThreshold();
  }
  
  if (config.ReadoutSettings()) {
    for (FHiCLconfig::ReadoutSettings_t const& settings
        : *(config.ReadoutSettings())
    ) {
      
      raw::Channel_t const channel = settings.Channel();
      
      if (settings.Baseline()) {
        raw::ADC_Count_t const value = *(settings.Baseline());
        if (algConfig.readoutBaselines.contains(channel)) {
          throw std::runtime_error{
            "Duplicate baseline setting for channel " + std::to_string(channel)
            + " (" + std::to_string(algConfig.readoutBaselines(channel))
            + ", then " + std::to_string(value) + ")."
            };
        }
        algConfig.readoutBaselines.set(channel, value);
      }
      
      if (settings.Threshold()) {
        raw::ADC_Count_t const value = *(settings.Threshold());
        if (algConfig.readoutThresholds.contains(channel)) {
          throw std::runtime_error{
            "Duplicate threshold setting for channel " + std::to_string(channel)
            + " (" + std::to_string(algConfig.readoutThresholds(channel))
            + ", then " + std::to_string(value) + ")."
            };
        }
        algConfig.readoutThresholds.set(channel, value);
      }
      
    } // for
  } // if
  
  algConfig.sharedADCrange = config.SharedADCrange();
  
  algConfig.tickDuration = config.TickDuration();
  return algConfig;
} // DrawPMTwaveforms::parseValidatedAlgorithmConfiguration()


auto DrawPMTwaveforms::makeBaselineEstimator() const -> BaselineEstimatorAlg_t {

  struct AlgoMaker {
    BaselineEstimatorAlg_t algo;
    
    void operator() (BaselineEstimatorFromWaveformStart::Config const& config)
      { algo.emplace<BaselineEstimatorFromWaveformStart>(config); }
    void operator() (BaselineFromAssociation::Config const& config)
      { algo.emplace<BaselineFromAssociation>(config); }
    void operator() (std::monostate const&) {}
  };
  
  AlgoMaker algoMaker;
  
  std::visit(algoMaker, fConfig.baseline.source);
  
  return std::move(algoMaker.algo);
} // DrawPMTwaveforms::makeBaselineEstimator()


void DrawPMTwaveforms::printConfigurationHelp(std::ostream& out) {
  
  out << "Configuration for the analysis algorithm:\n";
  Parameters const table
    { fhicl::Name{ DrawPMTwaveforms::ConfigurationKey } };
  table.print_allowed_configuration(out);
  out << std::endl;
  
} // DrawPMTwaveforms::printConfigurationHelp()


void DrawPMTwaveforms::setup(TDirectory* pDestDir) {
  
  fDestDir = pDestDir;
  
} // DrawPMTwaveforms::setup()


void DrawPMTwaveforms::prepare() {
  
  fNEvents = 0U;
  
} // DrawPMTwaveforms::prepare()


template <typename Event>
void DrawPMTwaveforms::analyze(Event const& event, art::EventID const& id) {
  
  ++fNEvents;
  
  //
  // read the data
  //
  auto const& waveforms
//     = event.template getProduct<std::vector<raw::OpDetWaveform>> // art 3.9; gallery...?
//     (fConfig.waveformTag);
    = *(event.template getValidHandle<std::vector<raw::OpDetWaveform>>
    (fConfig.waveformTag));
  
  optical_time triggerTime, beamGateTime; // 0 by default
  microseconds beamGateWidth { 0.0 };
  if (!fConfig.triggerTag.empty()) {
    auto const& triggers
//     = event.template getProduct<std::vector<raw::Trigger>> // art 3.9; gallery...?
//     (fConfig.triggerTag);
      = *(event.template getValidHandle<std::vector<raw::Trigger>>
        (fConfig.triggerTag))
      ;
    if (!triggers.empty()) {
      raw::Trigger const& trigger = triggers.front();
      triggerTime
        = optical_time::castFrom(microsecond{ trigger.TriggerTime() });
      beamGateTime
        = optical_time::castFrom(microsecond{ trigger.BeamGateTime() });
    } // if have trigger
    auto const& beamGates
//     = event.template getProduct<std::vector<sim::BeamGateInfo>> // art 3.9; gallery...?
//     (fConfig.triggerTag);
      = *(event.template getValidHandle<std::vector<sim::BeamGateInfo>>
        (fConfig.triggerTag))
      ;
    if (!beamGates.empty()) {
      sim::BeamGateInfo const& beamGate = beamGates.front();
      beamGateWidth = nanoseconds{ beamGate.Width() }; // stored in simulation time
    } // if have trigger

    mf::LogVerbatim{ "DrawPMTwaveforms" } << "Trigger time: " << triggerTime
      << "; beam gate: [ " << beamGateTime << " ; " << (beamGateTime + beamGateWidth)
      << " ] (" << beamGateWidth << ")";
  } // if specified trigger
  
  // prepare baseline algorithms
  if (fConfig.baseline.needBaselines()) {
    struct SetupBaselineAlg {
      Event const& event;
      void operator() (BaselineEstimatorFromWaveformStart& algo) const {}
      void operator() (BaselineFromAssociation& algo) const { algo.setup(event); }
      void operator() (std::monostate) const {}
    };
    std::visit(SetupBaselineAlg{ event }, fBaselineEstimator);
  }
  
  //
  // preselect the waveforms
  //
  std::vector<StatCollectorWithMinMaxAndMedian<double>> Baselines
    { fConfig.nChannels };
  std::vector<WaveformInfo_t> selectedWaveforms;
  for (auto const& [ iWaveform, waveform ]: util::enumerate(waveforms)) {
    optical_time const time { microsecond { waveform.TimeStamp() } };
    raw::Channel_t const channel = waveform.ChannelNumber();
    
    bool selected = fConfig.plotTimes.empty();
    for (ValueRange<optical_time> const& goodTime: fConfig.plotTimes) {
      if (!waveformTimeRange(waveform).overlaps(goodTime)) continue;
      selected = true;
      break;
    } // for time ranges
    if (!selected) continue;
    
    float baseline = 0.0; // no baseline
    if (fConfig.baseline.needBaselines()) {
      
      struct BaselineExtractor {
        raw::OpDetWaveform const& waveform;
        std::size_t iWaveform;
        
        float baseline = 0;
        
        void operator() (BaselineEstimatorFromWaveformStart const& algo)
          { baseline = algo.estimate(waveform).baseline; }
        void operator() (BaselineFromAssociation const& algo)
          { baseline = algo.estimate(iWaveform); }
        void operator() (std::monostate const&) {}
        
      };
      BaselineExtractor extractor{ waveform, iWaveform };
      std::visit(extractor, fBaselineEstimator);
      baseline = extractor.baseline;
      Baselines.at(channel).add(baseline);
    }
    
    selectedWaveforms.push_back(WaveformInfo_t{
        &waveform
      , triggerTime
      , beamGateTime
      , beamGateWidth
      , baseline
      , WaveformInfo_t::NoThreshold
      , fConfig.readoutBaselines(channel, WaveformInfo_t::NoHWSetting)
      , fConfig.readoutThresholds(channel, WaveformInfo_t::NoHWSetting)
      });
    
  } // for all waveforms
  
  if (fConfig.baseline.doPrint) {
    
    for (auto const& [ channel, stats ]: util::enumerate(Baselines)) {
      if (!stats.has_data()) continue;
      auto& bestStats = fBestBaselineEstimates.at(channel);
      if (bestStats.second.has_data() && bestStats.second.RMS() <= stats.RMS())
        continue;
      bestStats = { event.eventAuxiliary().id(), stats };
    } // for
    
  }
  
  //
  // cluster waveforms in time
  //
  
  std::vector<Cluster_t> waveformClusters
    = clusterWaveforms(selectedWaveforms, 2.0_us);
  
  //
  // draw each cluster
  //
  TDirectory* eventOutputDir = fDestDir->mkdir(
    ("R" + std::to_string(id.run()) + "E" + std::to_string(id.event())).c_str(),
    ("Run " + std::to_string(id.run()) + " event " + std::to_string(id.event()))
      .c_str()
    );
  
  for (Cluster_t const& cluster: waveformClusters) {
    
    std::unique_ptr<TDirectory> plots
      = plotWaveformCluster(cluster, id, *eventOutputDir);
    
    util::ROOT::TDirectoryChanger dg { eventOutputDir };
    plots->Write();
    
  } // for clusters
  
  eventOutputDir->Write();
  delete eventOutputDir;
  
} // DrawPMTwaveforms::analyze()


auto DrawPMTwaveforms::clusterWaveforms
  (std::vector<WaveformInfo_t> waveforms, microseconds duration) const
  -> std::vector<Cluster_t>
{
  //
  // simple clustering in time;
  // returned waveforms in each cluster are sorted by channel number
  //
  
  std::sort(waveforms.begin(), waveforms.end(), WaveformInfo_t::byTime);
  
  std::vector<Cluster_t> clusters;
  auto itWf = waveforms.begin();
  auto const wend = waveforms.end();
  
  if (itWf == wend) return clusters;
  
  Cluster_t currentCluster { *itWf };
  util::quantities::points::microsecond currentClusterTime
    { itWf->waveform->TimeStamp() };
  while (++itWf != wend) {
    
    util::quantities::points::microsecond const waveformTime
      { itWf->waveform->TimeStamp() };
    
    if (waveformTime - currentClusterTime >= duration) { // next cluster
      // close and store the current cluster
      clusters.push_back(std::move(currentCluster));
      currentCluster.clear(); // here is the new one
      currentClusterTime = waveformTime;
    } // if
    
    currentCluster.push_back(*itWf);
    
  } // for
  
  if (!currentCluster.empty()) clusters.push_back(std::move(currentCluster));
  
  return clusters;
} // DrawPMTwaveforms::clusterWaveforms()


auto DrawPMTwaveforms::clusterTime
  (Cluster_t const& waveforms) const -> optical_time
{
  double minTime = std::numeric_limits<double>::max();
  for (WaveformInfo_t const& wf: waveforms)
    if (wf->TimeStamp() < minTime) minTime = wf->TimeStamp();
  return optical_time{ util::quantities::points::microsecond{ minTime } };
} // DrawPMTwaveforms::clusterTime()


std::unique_ptr<TDirectory> DrawPMTwaveforms::plotWaveformCluster
  (Cluster_t const& cluster, art::EventID const& id, TDirectory& eventOutputDir)
  const
{
  
  optical_time const time = clusterTime(cluster);
  using std::to_string;
  auto outDir = std::make_unique<TDirectoryFile>(
    ("R" + to_string(id.run()) + "E" + to_string(id.event())
      + "TS" + to_string
        (static_cast<int>(std::round(time.convertInto<microsecond>().value())))
    ).c_str(),
    ("Run " + to_string(id.run()) + " event " + to_string(id.event())
      + " cluster at time " + to_string(time.convertInto<microsecond>())
    ).c_str(),
    "TDirectoryFile", &eventOutputDir
    );
  
  std::vector<Cluster_t> groups = groupWaveformCluster(cluster);
  
  mf::LogVerbatim log { "DrawPMTwaveforms" };
  log
    << "Run " << id.run() << " event " << id.event() << ": " << cluster.size()
    << " waveforms at t=" << time << ": channels";
  for (Cluster_t const& group: groups) {
    if (group.empty()) continue;
    
    std::unique_ptr<TCanvas> canvas
      = plotWaveformGroup(group, id, time, *outDir);
    if (!canvas) continue;
    
    auto const [ firstChannel, lastChannel ] = channelRange(group);
    log << "  " << firstChannel;
    if (lastChannel != firstChannel) log << "-" << lastChannel;
    
    util::ROOT::TDirectoryChanger dg { outDir.get() };
    canvas->Write();
    gPad = nullptr; // just in case
    
  } // for groups
  
  return outDir;
} // DrawPMTwaveforms::plotWaveformCluster()


auto DrawPMTwaveforms::groupWaveformCluster(Cluster_t const& waveforms) const
  -> std::vector<Cluster_t>
{
  //
  // groups by continuous position
  //
  
  constexpr int NChannels = 360;
  constexpr int ChannelsInGroup = 30;
  
  // hard-coding galore!
  std::vector<Cluster_t> groups{ NChannels / ChannelsInGroup };
  
  for (WaveformInfo_t const& wf: waveforms) {
    if (!wf) continue;
    
    int const groupNumber = wf->ChannelNumber() / ChannelsInGroup;
    groups[groupNumber].push_back(wf);
    
  } // for
  
  for (Cluster_t& group: groups) {
    std::sort(group.begin(), group.end(), WaveformInfo_t::byChannel);
  } // for
  
  return groups;
} // DrawPMTwaveforms::groupWaveformCluster()


std::unique_ptr<TCanvas> DrawPMTwaveforms::plotWaveformGroup(
  Cluster_t const& group, art::EventID const& id, optical_time time,
  TDirectory& clusterOutputDir
  ) const
{
  /*
   * index of the pad:
   *   Channel                 ->  TPad->cd()
   *   04  09  14  19  24  29       01  02  03  04  05  06
   *   03  08  13  18  23  28       07  08  09  10  11  12
   *   02  07  12  17  22  27       13  14  15  16  17  18
   *   01  06  11  16  21  26       19  20  21  22  23  24
   *   00  05  10  15  20  25       25  26  27  28  29  30
   * 
   * 
   *   Channel                    -> TPad->cd()
   *   04  07    14  17    24  27    01  02  03  04  05  06
   *  01    09  11    19  21    29   07  08  09  10  11  12
   *   03  06    13  16    23  26    13  14  15  16  17  18
   *  00    08  10    18  20    28   19  20  21  22  23  24
   *   02  05    12  15    22  25    25  26  27  28  29  30
   */
  auto const padPos = [](raw::Channel_t channel) constexpr
    {
      // channel -> pos
      constexpr int map[10] = { 19,  7, 25, 13,  1, 26, 14,  2, 20,  8 };
      return map[channel % 10] + 2 * (channel % 30 / 10);
    };
  auto leftLeaning = [](raw::Channel_t channel) constexpr
    {
      // channel -> pos
      constexpr bool map[10]
        = { true, true, false, false, false, true, true, true, false, false };
      return map[channel % 10];
    };
  static_assert(padPos( 0) == 19);  static_assert(leftLeaning( 0) ==  true);
  static_assert(padPos( 1) ==  7);  static_assert(leftLeaning( 1) ==  true);
  static_assert(padPos( 2) == 25);  static_assert(leftLeaning( 2) == false);
  static_assert(padPos( 3) == 13);  static_assert(leftLeaning( 3) == false);
  static_assert(padPos( 4) ==  1);  static_assert(leftLeaning( 4) == false);
  static_assert(padPos( 5) == 26);  static_assert(leftLeaning( 5) ==  true);
  static_assert(padPos( 6) == 14);  static_assert(leftLeaning( 6) ==  true);
  static_assert(padPos( 7) ==  2);  static_assert(leftLeaning( 7) ==  true);
  static_assert(padPos( 8) == 20);  static_assert(leftLeaning( 8) == false);
  static_assert(padPos( 9) ==  8);  static_assert(leftLeaning( 9) == false);
  static_assert(padPos(10) == 21);  static_assert(leftLeaning(10) ==  true);
  static_assert(padPos(11) ==  9);  static_assert(leftLeaning(11) ==  true);
  static_assert(padPos(12) == 27);  static_assert(leftLeaning(12) == false);
  static_assert(padPos(13) == 15);  static_assert(leftLeaning(13) == false);
  static_assert(padPos(14) ==  3);  static_assert(leftLeaning(14) == false);
  static_assert(padPos(15) == 28);  static_assert(leftLeaning(15) ==  true);
  static_assert(padPos(16) == 16);  static_assert(leftLeaning(16) ==  true);
  static_assert(padPos(17) ==  4);  static_assert(leftLeaning(17) ==  true);
  static_assert(padPos(18) == 22);  static_assert(leftLeaning(18) == false);
  static_assert(padPos(19) == 10);  static_assert(leftLeaning(19) == false);
  static_assert(padPos(20) == 23);  static_assert(leftLeaning(20) ==  true);
  static_assert(padPos(21) == 11);  static_assert(leftLeaning(21) ==  true);
  static_assert(padPos(22) == 29);  static_assert(leftLeaning(22) == false);
  static_assert(padPos(23) == 17);  static_assert(leftLeaning(23) == false);
  static_assert(padPos(24) ==  5);  static_assert(leftLeaning(24) == false);
  static_assert(padPos(25) == 30);  static_assert(leftLeaning(25) ==  true);
  static_assert(padPos(26) == 18);  static_assert(leftLeaning(26) ==  true);
  static_assert(padPos(27) ==  6);  static_assert(leftLeaning(27) ==  true);
  static_assert(padPos(28) == 24);  static_assert(leftLeaning(28) == false);
  static_assert(padPos(29) == 12);  static_assert(leftLeaning(29) == false);
  static_assert(padPos(30) == 19);  static_assert(leftLeaning(30) ==  true);
  
  auto const [ firstChannel, lastChannel ] = channelRange(group);
  
  auto const opticalToUS
    = [](optical_time t){ return t.convertInto<microsecond>().value(); };
  
  using std::to_string;
  util::ROOT::TDirectoryChanger dg { &clusterOutputDir };
  auto canvas = std::make_unique<TCanvas>(
    ("R" + to_string(id.run()) + "E" + to_string(id.event())
      + "TS" + to_string(static_cast<int>(std::round(opticalToUS(time))))
      + "CH" + to_string(firstChannel)
      + "_" + to_string(lastChannel)
      ).c_str(),
    ("Run " + to_string(id.run()) + " event " + to_string(id.event())
      + " cluster at time " + to_string(time.convertInto<microsecond>())
      + " channels " + to_string(firstChannel)
      + " -- " + to_string(lastChannel)
    ).c_str()
    );
  canvas->Divide(6, 5, 0.0, 0.0); // 6 columns, 5 rows, no margins
  std::vector<TGraph*> graphs{ 30, nullptr };
  bool const bSharedADCrange
    = fConfig.sharedADCrange.value_or(fConfig.baseline.subtract);
  lar::util::MinMaxCollector<double> sampleRange;
  for (WaveformInfo_t const& wf: group) {
    
    std::unique_ptr<TGraph> graph = drawWaveform(wf, id);
    if (!graph) continue;
    
    raw::Channel_t const channel = wf->ChannelNumber();
    
    int const subpad = padPos(channel);
    bool const leanLeft = leftLeaning(channel);
    TVirtualPad* pad = canvas->cd(subpad);
    pad->SetMargin( 
      0.04 + (leanLeft? 0.00: fConfig.staggerFraction), // left
      0.01 + (leanLeft? fConfig.staggerFraction: 0.00), // right
      0.05, 0.00  // bottom, top
      ); // reduced margins
    
    // clone the graph, let TCanvas manage that one
    TGraph* clone = static_cast<TGraph*>(graph->DrawClone("AL"));
    graphs[subpad - 1] = clone;
    clone->SetLineWidth(2);
    clone->SetLineColor(kBlue - 7); // tradition demands waveforms to be blue
    
    pad->SetGrid();
    pad->SetTicks();
    
    // track the (visualized) range
    pad->Update(); // this forces ROOT to update the coordinates stored in `pad`
    double const Ymin = pad->GetUymin(), Ymax = pad->GetUymax();
    lar::util::MinMaxCollector<double> localRange;
    localRange.add({ Ymin, Ymax });
    
    for (raw::ADC_Count_t level: { wf.hwBaseline, wf.hwThreshold }) {
      if (level == WaveformInfo_t::NoHWSetting) continue;
      if (fConfig.baseline.subtract) level -= wf.baseline;
      localRange.add(level);
    }
    
    // extend to include the added "level" lines in the range, if present
    if (clone->GetYaxis()) {
      clone->GetYaxis()->SetRangeUser(localRange.min(), localRange.max());
      pad->Update();
    }
    
    // if 
    if (bSharedADCrange)
      sampleRange.add({ localRange.min(), localRange.max() });
    
  } // for waveforms
  
  //
  // equalize sample ranges
  //
  if (bSharedADCrange && sampleRange.has_data()) {
    
    for (TGraph* graph: graphs) {
      if (!graph || !graph->GetYaxis()) continue;
      graph->GetYaxis()->SetRangeUser(sampleRange.min(), sampleRange.max());
    } // for graphs
    canvas->Update();
  } // if equalize ranges
  
  //
  // draw the trigger and beam lines
  //
  for (auto const& [ iPad, wf ]: util::enumerate(group)) {
    TVirtualPad* pad = canvas->GetPad(iPad + 1);
    if (!pad) continue;
    pad->cd();
    
    double const Xmin = pad->GetUxmin(), Xmax = pad->GetUxmax();
    
    if (wf.beamGateTime != WaveformInfo_t::NoTime) {
      TLine* beamGateLine = new TLine(
        opticalToUS(wf.beamGateTime), sampleRange.min(),
        opticalToUS(wf.beamGateTime), sampleRange.max()
        );
      beamGateLine->SetVertical();
      beamGateLine->SetLineColor(kYellow - 5);
      beamGateLine->SetLineWidth(2.0);
      beamGateLine->SetBit(kCannotPick);
      beamGateLine->Draw();
    }
    
    if (wf.beamGateWidth > 0_ns) {
      auto const endGateNS = opticalToUS(wf.beamGateTime + wf.beamGateWidth);
      TLine* beamGateEndLine = new TLine(
        endGateNS, sampleRange.min(),
        endGateNS, sampleRange.max()
        );
      beamGateEndLine->SetVertical();
      beamGateEndLine->SetLineColor(kYellow - 3);
      beamGateEndLine->SetLineWidth(1.5);
      beamGateEndLine->SetBit(kCannotPick);
      beamGateEndLine->Draw();
    }
    
    if (wf.triggerTime != WaveformInfo_t::NoTime) {
      TLine* triggerLine = new TLine(
        opticalToUS(wf.triggerTime), sampleRange.min(),
        opticalToUS(wf.triggerTime), sampleRange.max()
        );
      triggerLine->SetVertical();
      triggerLine->SetLineColor(kRed + 2);
      triggerLine->SetLineWidth(2.0);
      triggerLine->SetBit(kCannotPick);
      triggerLine->Draw();
    }
    
    if (fConfig.relThreshold) {
      double level = -static_cast<double>(fConfig.relThreshold.value());
      if (!fConfig.baseline.subtract) level += wf.baseline;
      
      TLine* baseLine = new TLine(Xmin, level, Xmax, level);
      baseLine->SetHorizontal();
      baseLine->SetLineStyle(kDashed);
      baseLine->SetLineColor(kBlue + 4);
      baseLine->SetLineWidth(2.0);
      baseLine->SetBit(kCannotPick);
      baseLine->Draw();
    }
    
    if (wf.hwBaseline != WaveformInfo_t::NoHWSetting) {
      
      double level = wf.hwBaseline;
      if (fConfig.baseline.subtract) level -= wf.baseline;
      
      TLine* baseLine = new TLine(Xmin, level, Xmax, level);
      baseLine->SetHorizontal();
      baseLine->SetLineStyle(kDashed);
      baseLine->SetLineColor(kBlue + 2);
      baseLine->SetLineWidth(2.0);
      baseLine->SetBit(kCannotPick);
      baseLine->Draw();
    }
    
    if (wf.hwThreshold != WaveformInfo_t::NoHWSetting) {
      
      double level = wf.hwThreshold;
      if (fConfig.baseline.subtract) level -= wf.baseline;
      
      TLine* thresholdLine = new TLine(Xmin, level, Xmax, level);
      thresholdLine->SetHorizontal();
      thresholdLine->SetLineStyle(kDotted);
      thresholdLine->SetLineColor(kRed);
      thresholdLine->SetLineWidth(2.0);
      thresholdLine->SetBit(kCannotPick);
      thresholdLine->Draw();
    }
    
  } // for
  
  canvas->cd(0);
  
  return canvas;
} // DrawPMTwaveforms::plotWaveformGroup()



std::pair<raw::Channel_t, raw::Channel_t> DrawPMTwaveforms::channelRange
  (Cluster_t const& waveforms)
{
  lar::util::MinMaxCollector<raw::Channel_t> range;
  for (WaveformInfo_t const& wf: waveforms)
    range.add(wf->ChannelNumber());
  return { range.min(), range.max() };
} // DrawPMTwaveforms::channelRange()


void DrawPMTwaveforms::printBaselines(BaselineEstimates_t const& baselines) const
{
  
  mf::LogInfo out{ "DrawPMTwaveforms" };
  out << "Baseline statistics from " << baselines.size() << " channels:";
  for (auto const& [ channel, IDandStats ]: util::enumerate(baselines)) {
    
    auto const& [ ID, stats ] = IDandStats;
    
    out << "\nCH " << channel << " :";
    if (!stats.has_data()) {
      out << " no data";
      continue;
    }
    raw::ADC_Count_t const hwBaseline
      = fConfig.readoutBaselines(channel, WaveformInfo_t::NoHWSetting);
    auto const medianBaseline = stats.median();
    out << " baseline " << stats.Average()
      << " +/- " << stats.RMS() << " from " << stats.N()
      << " waveforms (range " << (stats.max() - stats.min()) << " : "
      << stats.min() << " - " << stats.max() << "), median " << medianBaseline
      ;
    if (hwBaseline != WaveformInfo_t::NoHWSetting)
      out << "; HW baseline: " << hwBaseline;
    out << " [from R:" << ID.run() << " E:" << ID.event() << "]";
  } // for
  
} // DrawPMTwaveforms::printBaselines()


void DrawPMTwaveforms::finish() {
  
  if (fConfig.baseline.doPrint) printBaselines(fBestBaselineEstimates);
  
} // DrawPMTwaveforms::finish()


template <typename Stream>
void DrawPMTwaveforms::printConfig(Stream&& out) const {
  
  out << "DrawPMTwaveforms using:"
    << "\n * PMT waveforms from '" << fConfig.waveformTag.encode() << '\''
    ;
  if (!fConfig.triggerTag.empty()) {
    out << "\n * trigger information from '" << fConfig.triggerTag.encode()
      << "'";
  }
  if (!fConfig.plotTimes.empty()) {
    out << "\n * only plot waveforms overlapping these "
      << fConfig.plotTimes.size() << " time intervals:";
    for (ValueRange<optical_time> const& range: fConfig.plotTimes)
      out << " " << range;
  }
  {
    struct BaselineConfigPrinter {
      Stream& out;
      
      void operator()
        (BaselineEstimatorFromWaveformStart::Config const& params)
        const
        { out << "\n * baseline estimated from " << params.nSamples; }
      void operator() (BaselineFromAssociation::Config const& params) const
        { out << "\n * baseline from data product '" << params.assnsTag.encode() << "'"; }
      void operator() (std::monostate const&) const {}
    };
    std::visit(BaselineConfigPrinter{ out }, fConfig.baseline.source);
  }
  if (fConfig.baseline.subtract)
    out << "\n * subtract baseline in each plot";
  if (fConfig.relThreshold) {
    out << "\n * draw a threshold relative to the baseline of "
      << fConfig.relThreshold.value() << " ADC#";
  }
  
  out << "\n";
} // DrawPMTwaveforms::printConfig()


// -----------------------------------------------------------------------------
std::unique_ptr<TGraph> DrawPMTwaveforms::drawWaveform
  (WaveformInfo_t const& wf, art::EventID const& id) const
{
  optical_time const startTime { microsecond{ wf->TimeStamp() } };
  auto shape = std::make_unique<TGraph>(wf->size());
  using std::to_string;
  shape->SetNameTitle(
    ("WaveformR" + to_string(id.run()) + "E" + to_string(id.event())
      + "TS" + to_string(static_cast<int>(std::round(wf->TimeStamp())))
      + "Ch" + to_string(wf->ChannelNumber())
    ).c_str(),
    ("Run " + to_string(id.run()) + " event " + to_string(id.event())
     + ": PMT waveform at T=" + to_string(wf->TimeStamp()) + " #mus"
     + " channel " + to_string(wf->ChannelNumber())
     + ";sample time  [ "
      + to_string(optical_time::unit()) + " ]"
    ).c_str()
    );
  
  for (auto [ iSample, sample ]: util::enumerate(*(wf.waveform))) {
    optical_time const time = startTime + iSample * fConfig.tickDuration;
    shape->SetPoint(iSample, time.value(), sample - wf.baseline);
  }
  MF_LOG_TRACE("test") << "Waveform for channel " << wf->ChannelNumber()
    << " plotted: '" << shape->GetName()
    << "' (\"" << shape->GetTitle() << "\")";
  
  return shape;
} // DrawPMTwaveforms::drawWaveform()


// -----------------------------------------------------------------------------
std::string& stripLine(std::string& line) {
  static const char* blanks = " \t\r\n";
  std::string::size_type const start
    = std::min(line.find_first_not_of(blanks), line.size());
  std::string::size_type const end
    = std::min(line.find_last_not_of(blanks) + 1, line.size());
  if (start >= end) line.clear();
  else line = line.substr(start, end);
  return line;
} // stripLine()


class KeyValueParser {
    public:
  
  enum State_t {
    stSuccess,    // valid results are stored
    stFailure,    // generic failure; better to add specific ones below though
    stSkipToEnd,  // no result, the rest of the line should be ignored
    stNoMoreData, // there was no value available, but no need to skip
    stParserError
  };
  
  struct Error: std::runtime_error { using std::runtime_error::runtime_error; };
  
  // C++23: use std::expected<std::pair<std::string, std::string>, State_t>
  struct Result_t {
    State_t state = stFailure;
    std::string key, value;
    
    operator bool() const { return state == stSuccess; }
    bool operator!() const { return state != stSuccess; }
  };
  
  Result_t nextKeyValue(std::istream& stream) const
    {
      std::string key, value;
      
      if (!(stream >> key)) return { stNoMoreData };
      
      if (key.empty() || (key[0] == '#'))
        return { stSkipToEnd };
      
      // handle "key:value" with no spaces
      bool needColumn = true;
      if (auto const iCol = key.find(':'); iCol != std::string::npos) {
        value = key.substr(iCol + 1);
        key = key.substr(0, iCol);
        needColumn = false;
      }
      
      if (value.empty() && !(stream >> std::quoted(value)))
        throw Error{ "No value available for key '" + key + "'." };
      
      if (!value.empty()) {
        if (needColumn) {
          if (value.front() == ':') {
            value = value.substr(1);
            if (value.empty() && !(stream >> std::quoted(value)))
              throw Error{ "No value available for key '" + key + "'!" };
            needColumn = false;
          }
          else {
            throw Error{ "Key '" + key + "' and value '" + value
              + "' are not separated by ':'." };
          }
        }
        else if (value.front() == ':') {
          throw Error{ "Key '" + key + "' and value '" + value.substr(1)
            + "' are separated by multiple ':'." };
        }
      } // if value is not empty yet
      
      if (value.empty() || (value[0] == '#')) {
        throw Error{
          "Line abruptly ended with a comment while looking for the value of '"
          + key + "'"
          };
      }
      
      return { stSuccess, std::move(key), std::move(value) };
    } // nextKeyValue()
  
}; // KeyValueParser


// -----------------------------------------------------------------------------
class EventListParser {
  
    public:
  
  struct ParserError: std::runtime_error {
    using std::runtime_error::runtime_error;
  };
  
  struct ListEntry_t {
    static constexpr art::RunNumber_t NoRun
      = std::numeric_limits<art::RunNumber_t>::max();
    static constexpr art::EventNumber_t NoEvent
      = std::numeric_limits<art::EventNumber_t>::max();
    
    art::RunNumber_t run = NoRun;
    art::SubRunNumber_t subRun = 1;
    art::EventNumber_t firstEvent = NoEvent;
    art::EventNumber_t lastEvent = NoEvent;
    
    constexpr bool isValid() const
      { return run != NoRun && firstEvent != NoEvent && lastEvent >= firstEvent; }
    
    constexpr unsigned int nEvents() const
      {
        if (!isValid()) return 0;
        return (lastEvent == NoEvent)? 1: (lastEvent - firstEvent + 1);
      }
  }; // ListEntry_t
  
  using EventList_t = std::set<art::EventID>;
  
  EventList_t parseStream(std::istream& stream) const;
  
    private:
  
  ListEntry_t parseLine(std::istream& stream) const;
  
  void addToList(EventList_t& list, ListEntry_t const& entry) const;
  
}; // EventListParser


auto EventListParser::parseStream(std::istream& stream) const -> EventList_t {
  
  std::string line;
  unsigned int iLine = 0;
  
  EventList_t eventList;
  while (std::getline(stream, line)) {
    ++iLine;
    
    stripLine(line);
    if (line.empty() || (line[0] == '#')) continue; // empty or comment line
    
    std::istringstream lineStream{ line };
    
    try {
      addToList(eventList, parseLine(lineStream));
    }
    catch (std::runtime_error const& e) {
      mf::LogProblem("EventListParser") << "Error parsing line #" << iLine
        << " of the event list.";
      throw;
    }
    
  } // while
  
  if (!stream.eof()) {
    mf::LogWarning("EventListParser")
      << "Parsing of the event list stopped after " << (iLine+1)
      << " lines without reaching the end of file.";
  }
  
  return eventList;
} // EventListParser::parseStream()


auto EventListParser::parseLine(std::istream& stream) const -> ListEntry_t {
  
  ListEntry_t entry;
  KeyValueParser keyValueParser;
  while (stream) {
    
    auto [ parseState, key, value ] = keyValueParser.nextKeyValue(stream);
    if (parseState != KeyValueParser::stSuccess) break;
    
    try {
      auto toInt = [](std::string const& s)
        {
          char* str_end = nullptr;
          auto const val = std::strtol(s.c_str(), &str_end, 10);
          if (str_end != (s.data() + s.size())) {
            throw ParserError{ "Error converting '" + s
              + "' into an integer (error from: '"
              + s.substr(str_end - s.data()) + "'." };
          }
          return val;
        };
      
      if (key == "Run" || key == "R") {
        entry.run = toInt(value);
      }
      else if (key == "SubRun" || key == "S") {
        entry.subRun = toInt(value);
      }
      else if (key == "Event" || key == "E") {
        entry.firstEvent = toInt(value);
      }
      else if (key == "LastEvent" || key == "L") {
        entry.lastEvent = toInt(value);
      }
      else {
        throw ParserError
          { "Unsupported key: '" + key + "' (='" + value + "')." };
      }
      
    } // try
    catch (std::runtime_error const&) {
      mf::LogProblem("EventListParser")
        << "Error dealing with the value of key "
        << std::quoted(key) << " (" << std::quoted(value) << ")";
      throw;
    }
    
  } // while (stream)
  
  if (!entry.isValid()) {
    throw ParserError{ "Incomplete entry: needs at least Run and Event." };
  }
  
  return entry;
} // EventListParser::parseLine()


void EventListParser::addToList
  (EventList_t& list, ListEntry_t const& entry) const
{
  if (!entry.isValid()) return;
  
  art::EventNumber_t const lastEvent = entry.firstEvent + entry.nEvents();
  
  for (art::EventNumber_t event = entry.firstEvent; event < lastEvent; ++event)
    list.emplace(entry.run, entry.subRun, event);
  
} // EventListParser::addToList()


// -----------------------------------------------------------------------------


class EventLocationParser {
  
    public:
  
  using Entry_t = InputSpec_t;
  
  struct ParserError: std::runtime_error {
    using std::runtime_error::runtime_error;
  };
  
  struct ListEntry_t: Entry_t {
    bool isValid() const { return !inputFile.empty() && hasIndex(); }
  }; // ListEntry_t
  
  using EventList_t = std::vector<Entry_t>;
  
  EventList_t parseStream(std::istream& stream) const;
  
    private:
  
  ListEntry_t parseLine(std::istream& stream) const;
  
  void addToList(EventList_t& list, ListEntry_t entry) const;
  
}; // EventLocationParser


auto EventLocationParser::parseStream(std::istream& stream) const -> EventList_t {
  
  std::string line;
  unsigned int iLine = 0;
  
  EventList_t eventList;
  while (std::getline(stream, line)) {
    ++iLine;
    
    stripLine(line);
    if (line.empty() || (line[0] == '#')) continue; // empty or comment line
    
    std::istringstream lineStream{ line };
    
    try {
      addToList(eventList, parseLine(lineStream));
    }
    catch (std::runtime_error const& e) {
      mf::LogProblem("EventLocationParser") << "Error parsing line #" << iLine
        << " of the event list.";
      throw;
    }
    
  } // while
  
  if (!stream.eof()) {
    mf::LogWarning("EventLocationParser")
      << "Parsing of the event list stopped after " << (iLine+1)
      << " lines without reaching the end of file.";
  }
  
  return eventList;
} // EventLocationParser::parseStream()


auto EventLocationParser::parseLine(std::istream& stream) const -> ListEntry_t {
  
  auto toInt = [](std::string const& s)
    {
      char* str_end = nullptr;
      auto const val = std::strtol(s.c_str(), &str_end, 10);
      if (str_end != (s.data() + s.size())) {
        throw ParserError{ "Error converting '" + s
          + "' into an integer (error from: '"
          + s.substr(str_end - s.data()) + "'." };
      }
      return val;
    };
  
  ListEntry_t entry;
  KeyValueParser keyValueParser;
  while (stream) {
    
    auto [ parseState, key, value ] = keyValueParser.nextKeyValue(stream);
    if (parseState != KeyValueParser::stSuccess) break;
    
    try {
      if (key == "File" || key == "F") {
        entry.inputFile = std::move(value);
      }
      else if (key == "Index" || key == "I") {
        entry.index = toInt(value);
      }
      else {
        throw ParserError
          { "Unsupported key: '" + key + "' (='" + value + "')." };
      }
      
    } // try
    catch (std::runtime_error const&) {
      mf::LogProblem("EventLocationParser")
        << "Error dealing with the value of key "
        << std::quoted(key) << " (" << std::quoted(value) << ")";
      throw;
    }
    
  } // while (stream)
  
  if (!entry.isValid()) {
    throw ParserError{ "Incomplete entry: needs both File and Index." };
  }
  
  return entry;
} // EventLocationParser::parseLine()


void EventLocationParser::addToList
  (EventList_t& list, ListEntry_t entry) const
{
  if (entry.isValid()) list.push_back(std::move(entry));
} // EventLocationParser::addToList()


// -----------------------------------------------------------------------------
template <typename Parser>
auto parseInputList(std::string const& listPath, Parser&& parser = Parser{})
  -> decltype(parser.parseStream(std::declval<std::istream&>()))
{
  if (listPath.empty()) return {};
  
  std::ifstream inputFile{ listPath };
  if (!inputFile.is_open())
    throw std::runtime_error{ "Can't open input list '" + listPath + "'" };
  
  try {
    return parser.parseStream(inputFile);
  }
  catch (std::runtime_error const&) {
    mf::LogProblem("runAnalysis") << "Error parsing input file '"
      << listPath << "'.";
    throw;
  }
  
} // parseInputList()


// -----------------------------------------------------------------------------
namespace util {
  enum class InputType: unsigned int {
    FileList,
    EventList,
    EventLocation,
    NInputTypes,
    Default = FileList
  }; // InputType

  // ---------------------------------------------------------------------------
  template <>
  struct StandardSelectorFor<InputType>
    : public MultipleChoiceSelection<util::InputType>
  {
    StandardSelectorFor()
      : MultipleChoiceSelection<util::InputType>{
        { InputType::FileList, "filelist" },
        { InputType::EventList, "eventlist", "eventids", "IDs" },
        { InputType::EventLocation, "eventlocation", "locations" },
        { InputType::NInputTypes, "help" }
      }
      {}
  }; // StandardSelectorFor<InputType>
  
} // namespace util

using InputTypeSelector = util::StandardSelectorFor<util::InputType>;


struct AnalysisRunOptions_t {

  /// Path to the FHiCL configuration to be used for the services.
  std::string configFile;
  
  /// Collection of paths of input file names.
  std::vector<std::string> inputFiles;
  util::InputType inputType = util::InputType::NInputTypes;
  
  std::optional<std::string> outputFile;
  std::optional<unsigned int> maxEvents; // 0 means unset
  std::optional<unsigned int> skipEvents;
  
  std::set<art::EventID> selectEvents;
}; // AnalysisRunOptions_t


/**
 * @brief Runs the analysis macro.
 * @param config the analysis run configuration
 * @return an integer as exit code (0 means success)
 */
int runAnalysis(AnalysisRunOptions_t const& options) {
  
  TH1::AddDirectory(kFALSE); // do not register histograms in the current directory
  gROOT->SetBatch(kFALSE);
  
  /*
   * the "test" environment configuration
   */
  // read FHiCL configuration from a configuration file:
  fhicl::ParameterSet config
    = lar::standalone::ParseConfiguration(options.configFile);

  // set up message facility (always picked from "services.message")
  lar::standalone::SetupMessageFacility(config, "");

  auto const& analysisConfig = config.get<fhicl::ParameterSet>("analysis");
  
  // event loop options
  constexpr auto NoLimits = std::numeric_limits<unsigned int>::max();
  
  std::vector<std::string> inputFiles = options.inputFiles;
  unsigned int nSkip
    = options.skipEvents.value_or(analysisConfig.get("skipEvents", 0U));
  unsigned int const maxEvents
    = options.maxEvents.value_or(analysisConfig.get("maxEvents", NoLimits));
  if (analysisConfig.has_key("inputFile")) {
    inputFiles.push_back(analysisConfig.get<std::string>("inputFile"));
  }

  /*
   * the preparation of input file list
   */
  if (inputFiles.empty()) {
    throw std::runtime_error("An input file is required!");
  }
  
  // so far, do patchwork to accommodate all options for better or for worse
  std::vector<InputSpec_t> allInputSpecs;
  switch (options.inputType) {
    case util::InputType::FileList:
    case util::InputType::EventList:
      for (std::string path: expandInputFiles(inputFiles))
        allInputSpecs.push_back(InputSpec_t{ std::move(path) });
      break;
    case util::InputType::EventLocation:
      for (std::string const& inputFile: inputFiles)
        append(allInputSpecs, parseInputList<EventLocationParser>(inputFile));
      break;
    default: throw std::logic_error{ "Unexpected input type!" };
  } // switch input type

  /*
   * other parameters
   */

  /*
   * preparation of histogram output file
   */
  std::optional<std::string> outputFileName = options.outputFile;
  std::unique_ptr<TFile> pHistFile;
  if (!outputFileName && analysisConfig.has_key("histogramFile"))
    outputFileName = analysisConfig.get<std::string>("histogramFile");
  
  if (outputFileName) {
    mf::LogVerbatim("runAnalysis")
      << "Creating output file: '" << *outputFileName << "'" << std::endl;
    pHistFile = std::make_unique<TFile>(outputFileName->c_str(), "RECREATE");
  }

  /*
   * preparation of the algorithm class
   */
  
  // configuration from `ConfigurationKey` table of configuration file:
  DrawPMTwaveforms plotAlg {
    analysisConfig.get<fhicl::ParameterSet>
      (DrawPMTwaveforms::ConfigurationKey)
    };
  
  plotAlg.printConfig(mf::LogVerbatim{"runAnalysis"});
  
  plotAlg.setup(pHistFile.get());
  
  plotAlg.prepare();
  
  unsigned int numEvents { 0U };
  
  /*
   * the event loop
   */
  EventIteration eventIteration;
  switch (options.inputType) {
    case util::InputType::FileList:
      eventIteration = iterate<FileListReader>(allInputSpecs, maxEvents, nSkip);
      break;
    case util::InputType::EventList:
      {
        eventIteration = iterate<EventPickingReader>(
          allInputSpecs,
          std::set(begin(options.selectEvents), end(options.selectEvents)),
          maxEvents, nSkip
          );
      }
      break;
    case util::InputType::EventLocation:
      eventIteration
        = iterate<EventSeekingReader>(allInputSpecs, maxEvents, nSkip);
      break;
  } // switch input type
  assert(eventIteration);
  
  for (gallery::Event const& event: eventIteration) {
    
    art::EventID const& eventID = event.eventAuxiliary().eventID();
    
    // *************************************************************************
    // ***  SINGLE EVENT PROCESSING BEGIN  *************************************
    // *************************************************************************

    ++numEvents;
    {
      mf::LogVerbatim log("runAnalysis");
      log << "This is event " << event.fileEntry() << "-" << event.eventEntry()
        << ", " << eventID << " (" << numEvents;
      if (maxEvents < NoLimits) log << "/" << maxEvents;
      log << ")";
    }
    
    plotAlg.analyze(event, eventID);
    

    // *************************************************************************
    // ***  SINGLE EVENT PROCESSING END    *************************************
    // *************************************************************************

  } // for
  
  plotAlg.finish();
  
  pHistFile->Write();
  
  return 0;
} // runAnalysis()


/// Version with a single input file.
int runAnalysis(std::string configFile, std::string filename) {
  AnalysisRunOptions_t args;
  args.configFile = std::move(configFile);
  args.inputFiles.push_back(std::move(filename));
  return runAnalysis(args);
}

#if !defined(__CLING__)
int main(int argc, char** argv) {
  
  // the only thing required here is the configuration file;
  // everything else will be integrated with the content of that file
  // (but in case of conflict, command line arguments prevail)
  AnalysisRunOptions_t args;
  
  InputTypeSelector inputTypeSelector;
  
  unsigned int maxEvents = 0;
  unsigned int skipEvents = 0;
  std::string outputFile, inputTypeStr, selectEventFilePath;
  namespace po = boost::program_options;
  po::options_description desc("Options");
  desc.add_options()
    ("input", po::value(&args.inputFiles), "input file")
    ("config,c", po::value(&args.configFile)->required(),
      "FHiCL configuration")
    ("output,o", po::value(&outputFile),
      "output ROOT file")
    ("inputtype,f", po::value(&inputTypeStr),
      "type of input ('help' for a list)")
    ("select", po::value(&selectEventFilePath),
      "file in FHiCL format with the list of selected events")
    ("maxevents,n", po::value(&maxEvents),
      "maximum number of events (0 disables)")
    ("skip", po::value(&skipEvents),
      "skip this many events at start")
    ("help,h", "help")
    ;

  po::positional_options_description pos;
  pos.add("input", -1); // all positionals go into "input"

  po::variables_map vm;
  try {
    po::store(
      po::command_line_parser(argc, argv).options(desc).positional(pos).run(),
      vm
      );
    if (vm.count("help")) { 
      std::cout << desc
        << "\nValid input type options: "
          << inputTypeSelector.optionListString() << "."
        << "\nThe FHiCL configuration file follows the format:\n";
      DrawPMTwaveforms::printConfigurationHelp(std::cout);
      return 0;
    }
    po::notify(vm);
  } catch (const std::exception& e) {
    std::cerr << "Error: " << e.what() << "\n\n" << desc << "\n";
    return 2;
  }
  // one day Boost.ProgramOptions will support std::optional directly...
  if (vm.count("inputtype") > 0) {
    try {
      args.inputType = inputTypeSelector.parse(inputTypeStr);
    }
    catch (InputTypeSelector::UnknownOptionError const&) {
      std::cerr
        << "Invalid input type '" << inputTypeStr << "'. Valid options:\n"
        << inputTypeSelector.optionListDump(" - ");
      return 1;
    }
    if (args.inputType == util::InputType::NInputTypes) {
      std::cout << "Valid input type options:\n"
        << inputTypeSelector.optionListDump(" - ");
      return 0;
    }
  }
  
  if (vm.count("maxevents") > 0) args.maxEvents = maxEvents;
  if (vm.count("skip") > 0) args.skipEvents = skipEvents;
  if (vm.count("output") > 0) args.outputFile = outputFile;
  
  if (vm.count("select") > 0) {
    if (args.inputType == util::InputType::NInputTypes)
      args.inputType = util::InputType::EventList;
    if (args.inputType != util::InputType::EventList) {
      std::cerr << "Event selection list can be specified only when using '"
        << inputTypeSelector.get(util::InputType::EventList).name()
        << "' input type." << std::endl;
      return 1;
    }
    args.selectEvents = parseInputList<EventListParser>(selectEventFilePath);
  }
  
  if (args.inputType == util::InputType::NInputTypes)
    args.inputType = util::InputType::Default;

  return runAnalysis(args);
} // main()

#endif // !__CLING__

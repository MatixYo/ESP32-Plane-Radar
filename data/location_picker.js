// Location helper for the settings page: fills the latitude / longitude fields
// from a ZIP code or place search (Open-Meteo) or a tap on a map (Leaflet +
// OpenStreetMap). No API keys. Runs in the visitor's browser, which needs
// internet access; nothing is contacted until one of the buttons is used.
(function () {
  var box = document.getElementById('loc');
  var lat = document.getElementById('radar_lat');
  var lon = document.getElementById('radar_lon');
  if (!box || !lat || !lon) return;

  var LEAFLET = 'https://unpkg.com/leaflet@1.9.4/dist/leaflet';
  var OFFLINE = 'No internet access. Finish Wi-Fi setup first, then open this page ' +
      'again at the address shown on the radar.';
  var map, marker, leaflet;

  function add(parent, tag, props) {
    var el = document.createElement(tag);
    for (var k in props) el[k] = props[k];
    parent.appendChild(el);
    return el;
  }

  // The portal styles every div; undo that inside the map.
  add(document.head, 'style', {textContent:
      '#locmap{height:300px;padding:0}div[class^=leaflet]{padding:0;margin:0}' +
      '#loc button{margin:5px 0}'});
  add(box, 'label', {htmlFor: 'locq', textContent: 'Find location'});
  var query = add(box, 'input', {id: 'locq', type: 'text', maxLength: 60,
                                 placeholder: 'ZIP / postal code or city'});
  var search = add(box, 'button', {type: 'button', textContent: 'Search'});
  var results = add(box, 'div', {});
  var show = add(box, 'button', {type: 'button', textContent: 'Pick on map'});
  var mapDiv = add(box, 'div', {id: 'locmap', hidden: true});
  var note = add(box, 'div', {});
  note.setAttribute('role', 'status');

  function setLocation(la, lo, name) {
    lat.value = la.toFixed(6);
    lon.value = lo.toFixed(6);
    note.textContent = (name ? name + ' selected. ' : 'Location selected. ') +
        'Press Save to keep it.';
    if (marker) marker.setLatLng([la, lo]);
  }

  function loadLeaflet() {
    if (leaflet) return leaflet;
    leaflet = new Promise(function (resolve, reject) {
      add(document.head, 'link', {rel: 'stylesheet', crossOrigin: '',
          integrity: 'sha256-p4NxAoJBhIIN+hmNHrzRCf9tD/miZyoHS5obTRR9BMY=',
          href: LEAFLET + '.css'});
      add(document.head, 'script', {crossOrigin: '',
          integrity: 'sha256-20nQCchB9co0qIjJZRGuk2/Z9VM+kNiyxNV1lvTlZBo=',
          onload: resolve, onerror: reject, src: LEAFLET + '.js'});
    });
    leaflet.catch(function () { leaflet = null; });  // allow another try
    return leaflet;
  }

  function showMap() {
    return loadLeaflet().then(function () {
      var at = [parseFloat(lat.value) || 0, parseFloat(lon.value) || 0];
      mapDiv.hidden = false;
      if (map) {
        map.setView(at, 12);
        return;
      }
      map = L.map(mapDiv).setView(at, 12);
      L.tileLayer('https://tile.openstreetmap.org/{z}/{x}/{y}.png', {
        maxZoom: 19,
        attribution: '&copy; <a href="https://www.openstreetmap.org/copyright">OpenStreetMap</a>'
      }).addTo(map);
      marker = L.circleMarker(at, {radius: 9, color: '#d00'}).addTo(map);
      map.on('click', function (e) {
        var p = e.latlng.wrap();
        setLocation(p.lat, p.lng);
      });
      // The portal's width follows its content, so the map can be resized.
      if (window.ResizeObserver) {
        new ResizeObserver(function () { map.invalidateSize(); }).observe(mapDiv);
      }
      show.hidden = true;
    });
  }

  function choose(r) {
    results.textContent = '';
    setLocation(r.latitude, r.longitude, r.name);
    showMap().catch(function () {});  // the fields are already filled in
  }

  function runSearch() {
    var q = query.value.trim();
    if (q.length < 2) return;
    results.textContent = '';
    note.textContent = 'Searching...';
    search.disabled = true;
    fetch('https://geocoding-api.open-meteo.com/v1/search?count=6&name=' +
          encodeURIComponent(q)).then(function (res) {
      if (!res.ok) throw new Error('status');
      return res.json();
    }).then(function (data) {
      var found = data.results || [];
      note.textContent = found.length ? '' :
          'Nothing found. Try the city name alone, or pick on the map.';
      if (found.length === 1) return choose(found[0]);
      found.forEach(function (r) {
        var text = [r.name, r.admin1, r.country].filter(Boolean).join(', ');
        add(results, 'button', {type: 'button', textContent: text,
                                onclick: function () { choose(r); }});
      });
    }).catch(function (e) {
      note.textContent = e.message === 'status' ?
          'The search service is not available right now. Try the map.' : OFFLINE;
    }).then(function () { search.disabled = false; });
  }

  search.onclick = runSearch;
  query.onkeydown = function (e) {
    if (e.key === 'Enter') {  // do not submit the settings form
      e.preventDefault();
      runSearch();
    }
  };
  show.onclick = function () {
    note.textContent = '';
    showMap().then(function () {
      note.textContent = 'Tap the map to set the radar center.';
    }, function () { note.textContent = OFFLINE; });
  };
})();

// The least of a browser that resources/charts/klinechart.html and its chart library need, for
// tst_chart_page: elements without layout (all 900 x 500), a canvas that draws nothing, timers and
// animation frames that run when the test says so, dialogs that give the answers the test set.
var window = this;
var self = this;

function FakeStyle() {}
FakeStyle.prototype.setProperty = function(name, value) { this[name] = value; };

function FakeElement(tag) {
  var classes = {};
  this.tagName = tag.toUpperCase();
  this.style = new FakeStyle();
  this.children = [];
  this.handlers = {};
  this.attributes = {};
  this.textContent = '';
  this.disabled = false;
  this.clientWidth = 900;
  this.clientHeight = 500;
  this.classList = {
    add: function(c) { classes[c] = true; },
    remove: function(c) { delete classes[c]; },
    contains: function(c) { return !!classes[c]; }
  };
}
FakeElement.prototype = {
  appendChild: function(c) { this.children.push(c); return c; },
  insertBefore: function(c, before) {
    var at = this.children.indexOf(before);
    this.children.splice(at < 0 ? this.children.length : at, 0, c);
    return c;
  },
  removeChild: function(c) {
    var at = this.children.indexOf(c);
    if (at >= 0) this.children.splice(at, 1);
    return c;
  },
  setAttribute: function(k, v) { this.attributes[k] = v; },
  getAttribute: function(k) { return this.attributes[k]; },
  contains: function(e) {
    return e === this || this.children.some(function(c) { return c.contains && c.contains(e); });
  },
  getBoundingClientRect: function() { return { left: 0, top: 0, width: 900, height: 500, right: 900, bottom: 500 }; },
  addEventListener: function(type, f) { (this.handlers[type] = this.handlers[type] || []).push(f); },
  removeEventListener: function(type, f) {
    this.handlers[type] = (this.handlers[type] || []).filter(function(h) { return h !== f; });
  },
  getContext: function() { return context; },
  focus: function() {},
  get ownerDocument() { return document; },
  set innerHTML(html) { this.children = []; }
};

var drawn = []; // the texts painted since the test emptied it
var gradient = { addColorStop: function() {} };
var context = new Proxy({}, {
  get: function(state, name) {
    if (name === 'measureText') return function(text) { return { width: String(text).length * 7 }; };
    if (name === 'fillText') return function(text) { drawn.push(String(text)); };
    if (String(name).indexOf('create') === 0) return function() { return gradient; };
    return name in state ? state[name] : function() {};
  },
  set: function(state, name, value) { state[name] = value; return true; }
});

var document = new FakeElement('#document');
document.title = 'KLineChart';
document.documentElement = new FakeElement('html');
document.body = new FakeElement('body');
document.defaultView = window;
var windowHandlers = {};
function addEventListener(type, f) { (windowHandlers[type] = windowHandlers[type] || []).push(f); }
function removeEventListener(type, f) {
  windowHandlers[type] = (windowHandlers[type] || []).filter(function(h) { return h !== f; });
}
var elements = {};
document.getElementById = function(id) { return elements[id] || (elements[id] = new FakeElement('div')); };
document.createElement = function(tag) { return new FakeElement(tag); };
document.createTextNode = function(text) { var n = new FakeElement('#text'); n.textContent = text; return n; };
document.querySelectorAll = function() { return []; };

var navigator = { userAgent: 'test', platform: 'test' };
var devicePixelRatio = 1;
var clock = 1000000;
var performance = { now: function() { return clock; } };
function matchMedia() { return { addListener: function() {}, removeListener: function() {} }; }
function ResizeObserver(f) { this.f = f; }
ResizeObserver.prototype = { observe: function(e) { this.f([{ target: e }], this); }, disconnect: function() {} };
function getComputedStyle() {
  return { getPropertyValue: function(name) {
    return name === '--palette' ? '#111111,#222222' : name === '--font-px' ? '14' : '#808080';
  } };
}

// Dates as the library asks for them, always in UTC: which zone was wanted is kept.
var Intl = {
  DateTimeFormat: function(locale, options) {
    if (options.timeZone === 'No/Where') throw new RangeError('Invalid time zone');
    this.zone = options.timeZone || 'local';
  }
};
Intl.DateTimeFormat.prototype = {
  resolvedOptions: function() { return { timeZone: this.zone }; },
  formatToParts: function(date) {
    var iso = date.toISOString();
    return [['year', 0, 4], ['month', 5, 7], ['day', 8, 10], ['hour', 11, 13], ['minute', 14, 16], ['second', 17, 19]]
        .map(function(p) { return { type: p[0], value: iso.slice(p[1], p[2]) }; });
  }
};

if (!Promise.prototype.finally) {
  Promise.prototype.finally = function(f) {
    return this.then(function(v) { f(); return v; }, function(e) { f(); throw e; });
  };
}

// Timers and frames.
var waiting = {}, lastId = 0;
function setTimeout(f) { waiting[++lastId] = f; return lastId; }
function clearTimeout(id) { delete waiting[id]; }
var requestAnimationFrame = setTimeout, cancelAnimationFrame = clearTimeout;
function runWaiting() {
  for (var round = 0; round < 20 && Object.keys(waiting).length; round++) {
    var now = waiting;
    waiting = {};
    Object.keys(now).forEach(function(id) { now[id](clock); });
  }
}

// Dialogs: `asked` is what they said, `answer` what they return.
var asked = [], answer = null;
function prompt(text, initial) { asked.push(text + '|' + initial); return answer; }
function confirm(text) { asked.push(text); return answer; }
function alert(text) { asked.push(text); }

// The mouse on the chart and the keyboard on the page.
function fire(target, type, x, y, more) {
  clock += 1000;
  var e = { type: type, button: 0, clientX: x, clientY: y, pageX: x, pageY: y, timeStamp: clock, cancelable: true,
            target: target, composed: false, preventDefault: function() { this.prevented = true; },
            stopPropagation: function() {} };
  Object.keys(more || {}).forEach(function(k) { e[k] = more[k]; });
  (target.handlers[type] || []).slice().forEach(function(f) { f(e); });
  return e;
}
function mouseTarget(within) {
  if (within.handlers.mouseenter) return within;
  for (var i = 0; i < within.children.length; i++) {
    var found = mouseTarget(within.children[i]);
    if (found) return found;
  }
  return null;
}
function moveTo(x, y) {
  var chartArea = mouseTarget(document.getElementById('chart'));
  fire(chartArea, 'mouseenter', x, y);
  fire(chartArea, 'mousemove', x, y);
  runWaiting();
}
function press(x, y, button) {
  moveTo(x, y);
  fire(mouseTarget(document.getElementById('chart')), 'mousedown', x, y, { button: button || 0 });
}
function release(x, y, button) {
  fire(document.documentElement, 'mouseup', x, y, { button: button || 0 });
  runWaiting();
}
function click(x, y) { press(x, y); release(x, y); }
function drag(x1, y1, x2, y2) {
  press(x1, y1);
  fire(document.documentElement, 'mousemove', (x1 + x2) / 2, (y1 + y2) / 2);
  fire(document.documentElement, 'mousemove', x2, y2);
  release(x2, y2);
}
function key(name) { return fire(document, 'keydown', 0, 0, { key: name }).prevented === true; }

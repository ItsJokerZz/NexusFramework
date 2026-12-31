(function () {
  'use strict';

  var NX = window.NX;

  var DATABASE = 'webMAN';
  var VERSION = 2;
  var STORES = ['payloads', 'icons', 'nexus'];
  var database = null;

  function open() {
    if (database) return database;

    database = new Promise(function (resolve, reject) {
      if (!window.indexedDB) {
        reject(new NX.ApiError(-5, 'This browser cannot store files'));
        return;
      }

      var request = window.indexedDB.open(DATABASE, VERSION);

      request.onupgradeneeded = function () {
        STORES.forEach(function (name) {
          if (!request.result.objectStoreNames.contains(name)) request.result.createObjectStore(name);
        });
      };
      request.onsuccess = function () {
        request.result.onversionchange = function () {
          request.result.close();
          database = null;
        };
        resolve(request.result);
      };
      request.onerror = function () { reject(new NX.ApiError(-5, 'This browser refused to store files')); };
    });

    database.catch(function () { database = null; });
    return database;
  }

  function run(store, mode, action) {
    return open().then(function (db) {
      return new Promise(function (resolve, reject) {
        var transaction = db.transaction(store, mode);
        var request = action(transaction.objectStore(store));

        transaction.oncomplete = function () { resolve(request.result); };
        transaction.onabort = transaction.onerror = function () {
          reject(new NX.ApiError(-5, 'The browser could not store that', transaction.error ? transaction.error.message : ''));
        };
      });
    });
  }

  NX.store = {
    available: !!window.indexedDB,
    get: function (store, key) {
      return run(store, 'readonly', function (s) { return s.get(key); });
    },
    set: function (store, key, value) {
      return run(store, 'readwrite', function (s) { return s.put(value, key); });
    },
    remove: function (store, key) {
      return run(store, 'readwrite', function (s) { return s.delete(key); });
    },
    clear: function (store) {
      return run(store, 'readwrite', function (s) { return s.clear(); });
    },
    all: function (store) {
      var items = [];
      return run(store, 'readonly', function (s) {
        var request = s.openCursor();
        request.onsuccess = function () {
          var cursor = request.result;
          if (!cursor) return;
          items.push(cursor.value);
          cursor.continue();
        };
        return request;
      }).then(function () { return items; });
    }
  };
})();

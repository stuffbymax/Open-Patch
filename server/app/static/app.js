document.querySelectorAll("[data-copy]").forEach(function (b) {
  b.addEventListener("click", function () {
    var t = b.getAttribute("data-copy");
    (navigator.clipboard ? navigator.clipboard.writeText(t) : Promise.reject()).then(function () {
      var old = b.textContent; b.textContent = "Copied"; setTimeout(function () { b.textContent = old; }, 1200);
    }, function () { window.prompt("Copy this URL:", t); });
  });
});

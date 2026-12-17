const input = document.querySelector('input[type=search]')
if (input) {
  const menu = Array.from(document.querySelectorAll('select'))
  // Index the displayed summaries once, before filtering hides any reports.
  // Searching the full patches would match unrelated code and test fixtures.
  const rows = Array.from(document.querySelectorAll('[data-key]'), row => ({
    row,
    number: row.querySelector('.report-meta a')?.textContent.toLowerCase(),
    text: (row.innerText + ' ' + row.dataset.key).toLowerCase()
  }))
  function apply() {
    // Keep proposal numbers and PR references together, even in code-heavy reports.
    const parts = input.value.toLowerCase().match(/pr #\d*|(?:vm|image) \d+|\S+/g) || []
    let count = 0
    for (const { row, text, number } of rows) {
      const matches = parts.every(x => /^(vm|image) \d+$/.test(x) ? number === x : text.includes(x))
      row.hidden = !(matches &&
        menu.every(m => !m.value || row.dataset[m.name] === m.value))
      if (!row.hidden) count++
    }
    document.querySelector('output').textContent = count + ' of ' + rows.length
  }
  input.addEventListener('input', apply)
  for (const select of menu) select.addEventListener('change', apply)
  apply()
}

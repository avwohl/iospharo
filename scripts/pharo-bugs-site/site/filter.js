const input=document.querySelector('input[type=search]')
if(input) {
 const rows=Array.from(document.querySelectorAll('tr[data-key]'))
 const menu=Array.from(document.querySelectorAll('select'))
 function apply() {
  const parts=input.value.toLowerCase().trim().split(/\s+/)
  let count=0
  for(const row of rows){
   const hay=(row.innerText+' '+row.textContent+' '+row.dataset.key).toLowerCase()
   row.hidden=!(parts.every(x=>hay.includes(x)) && menu.every(m=>!m.value||row.dataset[m.name]===m.value))
   if(!row.hidden) count++
  }
  document.querySelector('output').textContent=count+' of '+rows.length
 }
 input.addEventListener('input',apply)
 for(const select of menu)select.addEventListener('change',apply)
 apply()
}

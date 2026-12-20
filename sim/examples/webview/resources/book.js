const save = document.getElementById('save');
if (window.TelaOS) {
    save.removeAttribute('hidden');
    save.onclick = () => TelaOS.postMessage('save');
    window.addEventListener('message', event => {
        if (event.data === 'saved') {
            save.textContent = 'В избранном';
            save.setAttribute('disabled', '');
        }
    });
}

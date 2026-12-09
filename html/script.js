function updateTime() {
        var date = new Date();
        var displayDate = date.toLocaleDateString();
        var displayTime = date.toLocaleTimeString();
        
    // Set the value of the textbox with id "current-date"
    document.getElementById('current-date').innerHTML = displayDate;
    // Set the value of the textbox with id "current-time"    
    document.getElementById('current-time').innerHTML = displayTime;        

    // Call requestAnimationFrame again to keep the time updated
    requestAnimationFrame(updateTime);
}

// Start the time updates
window.onload = function() {
    updateTime();
};

